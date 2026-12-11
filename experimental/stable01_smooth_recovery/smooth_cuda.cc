/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_cuda.hh"
#include "warp.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <mutex>

namespace stable01_smooth {
namespace {
static_assert(sizeof(Point) == sizeof(float) * 3);
static_assert(sizeof(Point) == sizeof(wp::vec3));
struct Runtime {
  void *context = nullptr, *module = nullptr, *laplacian = nullptr, *scatter = nullptr;
  Runtime()
  {
    const char *path = std::getenv("BLENDER_SCULPT_WARP_SMOOTH_PTX");
    if (!path || !*path || wp_init("1.19.0") != 0 || wp_cuda_device_get_arch(0) < 75) return;
    context = wp_cuda_context_create(0);
    if (!context) return;
    module = wp_cuda_load_module(context, path);
    if (!module) return;
    laplacian = wp_cuda_get_kernel(context, module, "sculpt_smooth_laplacian_b88c9770_cuda_kernel_forward");
    scatter = wp_cuda_get_kernel(context, module, "sculpt_smooth_scatter_4021f8a1_cuda_kernel_forward");
  }
  /* As in D13, the module/context are process resources. All dab allocations
   * are independently freed. A failed initialization is not retried per dab. */
};
struct Buffer {
  void *context, *ptr;
  Buffer(void *ctx, size_t bytes) : context(ctx), ptr(wp_alloc_device(ctx, bytes)) {}
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  ~Buffer() { if (ptr) wp_free_device(context, ptr); }
  template<class T> bool upload(const std::vector<T> &values)
  {
    return ptr && wp_memcpy_h2d(context, ptr, values.data(), sizeof(T) * values.size());
  }
};
bool finite(const Point &p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
}
bool solve_cuda(const Workset &w, sculpt_physics::smooth_recovery_d13::Policy policy,
                std::vector<Point> &output)
{
  namespace recovery = sculpt_physics::smooth_recovery_d13;
  output.clear();
  const size_t n = w.positions.size(), k = w.active.size();
  constexpr size_t budget = size_t(512) * 1024 * 1024;
  if (!n || !k || n > size_t(std::numeric_limits<int>::max() - 1) ||
      w.neighbors.size() > size_t(std::numeric_limits<int>::max()) ||
      k > n || k != w.weights.size() || k != w.normals.size() ||
      w.offsets.size() != n + 1 || w.offsets.front() != 0 ||
      w.offsets.back() != int(w.neighbors.size()) ||
      w.neighbors.empty() || !std::is_sorted(w.offsets.begin(), w.offsets.end()) ||
      !std::is_sorted(w.active.begin(), w.active.end()) ||
      std::adjacent_find(w.active.begin(), w.active.end()) != w.active.end() ||
      w.active.front() < 0 || size_t(w.active.back()) >= n ||
      !std::isfinite(w.reference_edge) || w.reference_edge <= 0 ||
      !std::isfinite(w.radius) || w.radius <= 0 ||
      (policy != recovery::Policy::Classic && policy != recovery::Policy::Original)) return false;
  const uint64_t bytes = uint64_t(n)*sizeof(Point) + uint64_t(n+1+w.neighbors.size())*sizeof(int) +
                         uint64_t(k)*(sizeof(int)+sizeof(float)+2*sizeof(Point));
  if (bytes > budget) return false;
  for (int neighbor : w.neighbors) if (neighbor < 0 || size_t(neighbor) >= n) return false;
  for (const Point &p : w.positions) if (!finite(p)) return false;
  for (const Point &p : w.normals) if (!finite(p)) return false;
  for (float weight : w.weights) if (!std::isfinite(weight) || weight <= 0 || weight > 1) return false;
  const auto plan = recovery::plan(policy, w.radius / double(w.reference_edge), k);
  if (plan.executed <= 0) return false;
  static std::mutex mutex;
  std::lock_guard<std::mutex> lock(mutex);
  static Runtime runtime;
  if (!runtime.context || !runtime.laplacian || !runtime.scatter) return false;
  void *ctx = runtime.context;
  Buffer pos(ctx, n*sizeof(Point)), offsets(ctx, (n+1)*sizeof(int)),
         neighbors(ctx, w.neighbors.size()*sizeof(int)), active(ctx, k*sizeof(int)),
         weights(ctx, k*sizeof(float)), normals(ctx, k*sizeof(Point)), compact(ctx, k*sizeof(Point));
  if (!pos.upload(w.positions) || !offsets.upload(w.offsets) || !neighbors.upload(w.neighbors) ||
      !active.upload(w.active) || !weights.upload(w.weights) || !normals.upload(w.normals) ||
      !compact.ptr) return false;
  wp::array_t<wp::vec3> p(static_cast<wp::vec3 *>(pos.ptr), int(n));
  wp::array_t<int> o(static_cast<int *>(offsets.ptr), int(n+1));
  wp::array_t<int> e(static_cast<int *>(neighbors.ptr), int(w.neighbors.size()));
  wp::array_t<int> a(static_cast<int *>(active.ptr), int(k));
  wp::array_t<float> f(static_cast<float *>(weights.ptr), int(k));
  wp::array_t<wp::vec3> v(static_cast<wp::vec3 *>(normals.ptr), int(k));
  wp::array_t<wp::vec3> c(static_cast<wp::vec3 *>(compact.ptr), int(k));
  wp::launch_bounds_t<1> bounds;
  bounds.shape[0] = uint32_t(k); bounds.size = k; bounds.coord_mult = 1;
  int mode = plan.kernel_mode;
  float scale = 1.0f, edge = w.reference_edge;
  std::vector<Point> staged(k);
  bool ok = true;
  for (int i=0; i<plan.executed; ++i) {
    void *args[] = {&bounds,&p,&o,&e,&a,&f,&v,&mode,&scale,&edge,&c};
    void *scatter[] = {&bounds,&a,&c,&p};
    if (wp_cuda_launch_kernel(ctx,runtime.laplacian,k,0,256,1,1,0,args,nullptr,nullptr)!=0 ||
        wp_cuda_launch_kernel(ctx,runtime.scatter,k,0,256,1,1,0,scatter,nullptr,nullptr)!=0) {
      ok=false; break;
    }
  }
  const bool joined = wp_cuda_context_synchronize(ctx);
  if (!ok || !joined || !wp_memcpy_d2h(ctx,staged.data(),compact.ptr,k*sizeof(Point))) return false;
  for (const Point &value : staged) if (!finite(value)) return false;
  output.swap(staged);
  if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG")) {
    std::printf("[STABLE01_SMOOTH_CUDA] policy=%s mode=%d active=%zu requested=%d executed=%d\n",
                recovery::name(policy),mode,k,plan.requested,plan.executed);
  }
  return true;
}
}
