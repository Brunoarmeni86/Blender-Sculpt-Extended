/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_cuda.hh"
#include "smooth_position_upload.hh"
#include "warp.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#ifdef WITH_STABLE01_SMOOTH_WARP
#  include "BKE_appdir.hh"
#endif

namespace stable01_smooth {
namespace {
static_assert(sizeof(Point) == sizeof(float) * 3);
static_assert(sizeof(Point) == sizeof(wp::vec3));
struct Runtime {
  void *context = nullptr, *module = nullptr, *laplacian = nullptr, *scatter = nullptr;
  Runtime()
  {
    const char *path = std::getenv("BLENDER_SCULPT_WARP_SMOOTH_PTX");
    std::string installed_path;
#ifdef WITH_STABLE01_SMOOTH_WARP
    // Resolve beside the actual executable, never against the working directory.
    // The standalone smoke still requires an explicit path.
    if (!path || !*path) {
      installed_path = std::string(blender::BKE_appdir_program_dir()) + "/bse_smooth_a3.ptx";
      path = installed_path.c_str();
    }
#endif
    if (!path || !*path || wp_init("1.19.0") != 0 || wp_cuda_device_get_arch(0) < 75) return;
    context = wp_cuda_context_create(0);
    if (!context) return;
    module = wp_cuda_load_module(context, path);
    if (!module) return;
    laplacian = wp_cuda_get_kernel(context, module, "sculpt_smooth_laplacian_b88c9770_cuda_kernel_forward");
    scatter = wp_cuda_get_kernel(context, module, "sculpt_smooth_scatter_4021f8a1_cuda_kernel_forward");
  }
  /* As in D13, the module/context are process resources. All dab allocations
   * are bounded by the reusable cache below. A failed initialization is not retried per dab. */
};
/* Warp 1.19's C ABI declares H2D source as void *, although the
 * transfer reads host bytes. Keep caller inputs const and adapt only
 * at this ABI boundary; no host writes or ownership transfer. */
bool upload_host_bytes(void *context, void *destination, const void *source, size_t bytes)
{
  return wp_memcpy_h2d(context, destination, const_cast<void *>(source), bytes);
}
struct Buffer {
  void *context, *ptr = nullptr;
  size_t capacity = 0;
  explicit Buffer(void *ctx) : context(ctx) {}
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  ~Buffer() { reset(); }
  void reset()
  {
    if (ptr) wp_free_device(context, ptr);
    ptr = nullptr;
    capacity = 0;
  }
  bool reserve(size_t bytes, unsigned &allocations)
  {
    if (ptr && capacity >= bytes) return true;
    reset();
    ptr = wp_alloc_device(context, bytes);
    if (!ptr) return false;
    capacity = bytes;
    ++allocations;
    return true;
  }
  template<class T> bool upload(const std::vector<T> &values)
  {
    return ptr && values.size() <= capacity / sizeof(T) &&
           upload_host_bytes(context, ptr, values.data(), sizeof(T) * values.size());
  }
};
/* Single serialized scratch cache, never an authority for Blender positions.
 * CSR reuse requires exact content equality, not pointer identity or a hash.
 * Retain capacity only within the existing device budget. */
struct Cache {
  Buffer pos, offsets, neighbors, active, weights, normals, compact;
  std::vector<int> host_offsets, host_neighbors;
  std::vector<Point> previous_input;
  std::vector<int> previous_active;
  bool positions_valid = false;
  size_t vertices = 0, edges = 0, active_capacity = 0;
  bool csr_valid = false, poisoned = false;
  explicit Cache(void *ctx)
      : pos(ctx), offsets(ctx), neighbors(ctx), active(ctx), weights(ctx), normals(ctx), compact(ctx)
  {}
  void reset_active()
  {
    active.reset(); weights.reset(); normals.reset(); compact.reset();
    active_capacity = 0;
  }
  void reset_shape(size_t n, size_t e)
  {
    pos.reset(); offsets.reset(); neighbors.reset(); reset_active();
    host_offsets.clear(); host_neighbors.clear();
    std::vector<Point>().swap(previous_input);
    std::vector<int>().swap(previous_active);
    positions_valid=false;
    vertices = n; edges = e; csr_valid = false;
  }
  void invalidate_after_failure(void *ctx)
  {
    csr_valid = false;
    positions_valid = false;
    /* Do not reuse or release potentially in-flight allocations after a failed join. */
    if (!wp_cuda_context_synchronize(ctx)) poisoned = true;
  }
};
bool finite(const Point &p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
}
bool solve_cuda(const Workset &w, sculpt_physics::smooth_recovery_d13::Policy policy,
                std::vector<Point> &output)
{
  return solve_cuda(w,policy,output,w.offsets,w.neighbors);
}
bool solve_cuda(const Workset &w, sculpt_physics::smooth_recovery_d13::Policy policy,
                std::vector<Point> &output,
                const std::vector<int> &csr_offsets,
                const std::vector<int> &csr_neighbors)
{
  namespace recovery = sculpt_physics::smooth_recovery_d13;
  output.clear();
  const size_t n = w.positions.size(), k = w.active.size();
  constexpr size_t budget = size_t(512) * 1024 * 1024;
  if (!n || !k || n > size_t(std::numeric_limits<int>::max() - 1) ||
      csr_neighbors.size() > size_t(std::numeric_limits<int>::max()) ||
      k > n || k != w.weights.size() || k != w.normals.size() ||
      csr_offsets.size() != n + 1 || csr_offsets.front() != 0 ||
      csr_offsets.back() != int(csr_neighbors.size()) ||
      csr_neighbors.empty() || !std::is_sorted(csr_offsets.begin(), csr_offsets.end()) ||
      !std::is_sorted(w.active.begin(), w.active.end()) ||
      std::adjacent_find(w.active.begin(), w.active.end()) != w.active.end() ||
      w.active.front() < 0 || size_t(w.active.back()) >= n ||
      !std::isfinite(w.reference_edge) || w.reference_edge <= 0 ||
      !std::isfinite(w.radius) || w.radius <= 0 ||
      (policy != recovery::Policy::Classic && policy != recovery::Policy::Original)) return false;
  const uint64_t bytes = uint64_t(n)*sizeof(Point) + uint64_t(n+1+csr_neighbors.size())*sizeof(int) +
                         uint64_t(k)*(sizeof(int)+sizeof(float)+2*sizeof(Point));
  if (bytes > budget) return false;
  for (int neighbor : csr_neighbors) if (neighbor < 0 || size_t(neighbor) >= n) return false;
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
  /* Deliberately process-lived like Runtime: if a CUDA join fails, do not
   * invoke device frees on possibly outstanding work during static teardown. */
  static Cache *cache_ptr = new Cache(ctx);
  Cache &cache = *cache_ptr;
  if (cache.poisoned) return false;
  if (cache.vertices != n || cache.edges != csr_neighbors.size())
    cache.reset_shape(n, csr_neighbors.size());
  const uint64_t fixed_bytes = uint64_t(n)*sizeof(Point) +
                               uint64_t(n+1+csr_neighbors.size())*sizeof(int);
  constexpr size_t active_stride = sizeof(int)+sizeof(float)+2*sizeof(Point);
  const size_t max_active = size_t((budget-fixed_bytes)/active_stride);
  if (cache.active_capacity > max_active) cache.reset_active();
  cache.active_capacity = std::max(cache.active_capacity, k);
  auto &pos=cache.pos; auto &offsets=cache.offsets; auto &neighbors=cache.neighbors;
  auto &active=cache.active; auto &weights=cache.weights; auto &normals=cache.normals;
  auto &compact=cache.compact;
  unsigned allocations=0;
  const bool csr_hit = cache.csr_valid && cache.host_offsets == csr_offsets &&
                       cache.host_neighbors == csr_neighbors;
  /* Finish all throwing host staging before transfers or launches. */
  std::vector<Point> staged(k);
  constexpr size_t mirror_budget = size_t(64)*1024*1024;
  const bool retain_positions = n*sizeof(Point)+k*sizeof(int)<=mirror_budget;
  const bool force_full = w.force_full_positions ||
                          std::getenv("BLENDER_SCULPT_SMOOTH_FULL_UPLOAD")!=nullptr;
  const auto upload=plan_position_upload(w.positions,cache.previous_input,
                                         cache.previous_active,
                                         cache.positions_valid && pos.ptr && retain_positions,
                                         force_full);
  /* Stage the CPU mirror and dirty list before transfers. A later error must
   * invalidate the mirror, so it can never certify a partially updated GPU. */
  cache.positions_valid=false;
  if (retain_positions) {
    if (upload.full) cache.previous_input=w.positions;
    else for (const auto &range:upload.ranges)
      std::copy(w.positions.begin()+range.begin,w.positions.begin()+range.end,
                cache.previous_input.begin()+range.begin);
    cache.previous_active=w.active;
  }
  else {
    std::vector<Point>().swap(cache.previous_input);
    std::vector<int>().swap(cache.previous_active);
  }
  if (!csr_hit) {
    cache.csr_valid=false;
    cache.host_offsets=csr_offsets;
    cache.host_neighbors=csr_neighbors;
  }
  const size_t cap=cache.active_capacity;
  if (!pos.reserve(n*sizeof(Point),allocations) ||
      !offsets.reserve((n+1)*sizeof(int),allocations) ||
      !neighbors.reserve(csr_neighbors.size()*sizeof(int),allocations) ||
      !active.reserve(cap*sizeof(int),allocations) ||
      !weights.reserve(cap*sizeof(float),allocations) ||
      !normals.reserve(cap*sizeof(Point),allocations) ||
      !compact.reserve(cap*sizeof(Point),allocations)) {
    cache.csr_valid=false;
    return false;
  }
  bool positions_uploaded=true;
  for (const auto &range:upload.ranges) {
    auto *dst=static_cast<unsigned char *>(pos.ptr)+range.begin*sizeof(Point);
    if (!upload_host_bytes(ctx,dst,w.positions.data()+range.begin,
                       (range.end-range.begin)*sizeof(Point))) {
      positions_uploaded=false; break;
    }
  }
  if (!positions_uploaded ||
      (!csr_hit && (!offsets.upload(csr_offsets) || !neighbors.upload(csr_neighbors))) ||
      !active.upload(w.active) || !weights.upload(w.weights) || !normals.upload(w.normals)) {
    cache.invalidate_after_failure(ctx);
    return false;
  }
  wp::array_t<wp::vec3> p(static_cast<wp::vec3 *>(pos.ptr), int(n));
  wp::array_t<int> o(static_cast<int *>(offsets.ptr), int(n+1));
  wp::array_t<int> e(static_cast<int *>(neighbors.ptr), int(csr_neighbors.size()));
  wp::array_t<int> a(static_cast<int *>(active.ptr), int(k));
  wp::array_t<float> f(static_cast<float *>(weights.ptr), int(k));
  wp::array_t<wp::vec3> v(static_cast<wp::vec3 *>(normals.ptr), int(k));
  wp::array_t<wp::vec3> c(static_cast<wp::vec3 *>(compact.ptr), int(k));
  wp::launch_bounds_t<1> bounds;
  bounds.shape[0] = uint32_t(k); bounds.size = k; bounds.coord_mult = 1;
  int mode = plan.kernel_mode;
  float scale = 1.0f, edge = w.reference_edge;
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
  if (!joined) {
    cache.csr_valid=false;
    cache.poisoned=true;
    return false;
  }
  if (!ok || !wp_memcpy_d2h(ctx,staged.data(),compact.ptr,k*sizeof(Point))) {
    cache.invalidate_after_failure(ctx);
    return false;
  }
  for (const Point &value : staged) if (!finite(value)) {
    cache.csr_valid=false;
    return false;
  }
  cache.csr_valid=true;
  cache.positions_valid=retain_positions;
  output.swap(staged);
  if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG")) {
    const size_t csr_bytes = csr_hit ? 0 : (n+1+csr_neighbors.size())*sizeof(int);
    const size_t h2d_bytes = csr_bytes+upload.points*sizeof(Point)+k*(sizeof(int)+sizeof(float)+sizeof(Point));
    std::printf("[STABLE01_SMOOTH_CUDA] policy=%s mode=%d active=%zu requested=%d executed=%d csr_hit=%d allocations=%u h2d_bytes=%zu d2h_bytes=%zu reserved_bytes=%zu pos_full=%d pos_ranges=%zu pos_points=%zu pos_bytes=%zu\n",
                recovery::name(policy),mode,k,plan.requested,plan.executed,int(csr_hit),
                allocations,h2d_bytes,k*sizeof(Point),size_t(fixed_bytes)+cap*active_stride,
                int(upload.full),upload.ranges.size(),upload.points,upload.points*sizeof(Point));
  }
  return true;
}
}
