/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <memory>
#include <thread>
#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif
#include "BLI_task.hh"
#include "sculpt_polypaint_bake_consumer.hh"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include "BKE_customdata.hh"
#include "ED_sculpt.hh"
#include "BKE_lib_id.hh"
#include "BLI_string.h"
#include <vector>
#include "BKE_attribute.hh"
#include "BKE_image.hh"
#include "BKE_main.hh"
#include "WM_api.hh"
#include "DNA_screen_types.h"
#include "BKE_screen.hh"
#include "BKE_global.hh"
#include "BKE_mesh.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BLI_array.hh"
#include "BLI_math_vector_types.hh"
#include "DNA_image_types.h"
#include "IMB_imbuf_types.hh"

/* UV_POLYPAINT_BAKE_V01. CPU, base-corner bilinear UV patches.
 * Reads master color directly, independent of displayed sculpt level.
 * Each invocation creates one image, never overwrites an existing image. */
namespace blender::ed::sculpt_paint {
namespace polypaint_uv_v01 {
static bool inverse_patch(const float2 &a, const float2 &b, const float2 &c,
                          const float2 &d, const double sample_x, const double sample_y, float &u, float &v)
{
  /* Translate to patch-local coordinates before solving; high UDIM rows
   * otherwise lose precision in the weighted sum of absolute UVs. */
  const double bx=double(b.x)-a.x, by=double(b.y)-a.y;
  const double cx=double(c.x)-a.x, cy=double(c.y)-a.y;
  const double dx=double(d.x)-b.x-c.x+a.x, dy=double(d.y)-b.y-c.y+a.y;
  const double px=sample_x-a.x, py=sample_y-a.y;
  double x=0.5, y=0.5;
  for (int i=0; i<16; ++i) {
    const double ex=bx*x+cx*y+dx*x*y-px, ey=by*x+cy*y+dy*x*y-py;
    const double ux=bx+dx*y, uy=by+dy*y, vx=cx+dx*x, vy=cy+dy*x;
    const double det=ux*vy-uy*vx;
    if (!std::isfinite(det) || std::abs(det)<1e-20) return false;
    const double su=(ex*vy-ey*vx)/det, sv=(ux*ey-uy*ex)/det;
    x-=su; y-=sv;
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    if (std::abs(su)+std::abs(sv)<1e-6) break;
  }
  const double ex=bx*x+cx*y+dx*x*y-px, ey=by*x+cy*y+dy*x*y-py;
  if (x < -2e-5 || x > 1.00002 || y < -2e-5 || y > 1.00002 ||
      std::abs(ex)+std::abs(ey)>=2e-5) return false;
  u=float(x); v=float(y);
  return true;
}

/* Match the Multipass UV selector: an explicit name must identify a UV map;
 * the only unambiguous fallback without active metadata is a single UV map. */
static bool resolve_uv_name(const Mesh &mesh, char (&name)[256])
{
  const auto names = mesh.uv_map_names();
  if (name[0]) {
    for (const auto &candidate : names) {
      if (std::string(candidate) == name) return true;
    }
    return false;
  }
  std::string active(mesh.active_uv_map_name());
  if (active.empty() && names.size() == 1) active = std::string(*names.begin());
  if (active.empty()) return false;
  BLI_strncpy(name, active.c_str(), sizeof(name));
  return true;
}

/* Keep the single-tile raster kernel independent of the RNA tile selection. */
/* Optional destinations are owned by the caller, which must roll back the
 * entire job on failure. Never pass pre-existing user images here. */
struct BakeControl {
  std::atomic<bool> stop{false};
  enum class Phase { Discovery, Allocation, Raster, Publication, Finished, Failed, Cancelled };
  std::atomic<Phase> phase{Phase::Discovery};
  std::atomic<int> total_tiles{0};
  std::atomic<int> active_tile{0};
  std::atomic<int> completed_tiles{0};
  /* Borrowed only for a synchronous invocation; owner outlives all raster workers. */
  const std::atomic<bool> *external_stop = nullptr;
  bool cancelled() const {
    return stop.load(std::memory_order_relaxed) ||
           (external_stop && external_stop->load(std::memory_order_relaxed));
  }
};

/* Owned UV/topology snapshot; no borrowed UV attribute storage survives capture.
 * Color sampling still requires the live mesh and modifier on the main thread. */
static uint64_t raster_memory_budget()
{
#ifdef _WIN32
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof(memory);
  if (!GlobalMemoryStatusEx(&memory)) return 0;
  const uint64_t reserve = 2ull << 30;
  return memory.ullAvailPhys > reserve ? (memory.ullAvailPhys-reserve)/2 : 0;
#else
  return 2ull << 30;
#endif
}

struct RasterGeometry {
  uint64_t admission_budget = 0;
  uint64_t bytes() const {
    return uint64_t(uv.capacity()) * sizeof(float2) + uint64_t(offsets.capacity()) * sizeof(int);
  }
  std::vector<float2> uv;
  std::vector<int> offsets;
};

using OwnedColorPatch = bke::multires_layers::PolypaintOwnedBakePatch;
struct RasterColor {
  std::vector<OwnedColorPatch> patches;
  int corners = 0;
  int outputs = 0;
};

struct RasterSettings {
  int resolution;
  int samples;
  int margin;
  bool direct;
  bool prepared;
  bool grouped;
  bool regional;
};

static RasterSettings capture_raster_settings(wmOperator *op)
{
  const auto enabled = [](const char *name) {
    const char *value = std::getenv(name);
    return value && std::strcmp(value, "1") == 0;
  };
  return {RNA_int_get(op->ptr, "resolution"), RNA_int_get(op->ptr, "samples"),
          RNA_int_get(op->ptr, "margin"), enabled("BLENDER_POLYPAINT_DIRECT_V01"),
          enabled("BLENDER_POLYPAINT_PREPARED_V01"), enabled("BLENDER_POLYPAINT_GROUP_V01"),
          enabled("BLENDER_POLYPAINT_REGIONAL_V01")};
}

/* Context-free regional dispatch. The caller owns all buffers until workers join. */
template<typename UV, typename Cancel, typename RasterBand>
static void raster_dispatch_bands(const OffsetIndices<int> faces,
                                  const UV &uv,
                                  const int size,
                                  const int tx,
                                  const int ty,
                                  const bool regional,
                                  std::vector<std::vector<int>> &index,
                                  const Cancel &cancelled,
                                  const RasterBand &raster_band)
{
  if (regional) {
    const int band_count = (size + 31) / 32;
    index.resize(band_count);
    for (auto &band : index) band.clear();
    int64_t entries = 0;
    uint64_t retained = 0;
    constexpr uint64_t capacity_limit = 8000000;
    for (const auto &band : index) retained += band.capacity();
    bool indexed = true;
    for (const int fi : faces.index_range()) {
      if (cancelled()) return;
      const IndexRange face=faces[fi];
      if (face.size()<3) continue;
      const float2 first_point=uv[face.start()];
      float lo=first_point.y-ty, hi=lo, left=first_point.x-tx, right=left;
      for (const int ci : face) {
        const float2 point=uv[ci];
        lo=std::min(lo,point.y-ty);
        hi=std::max(hi,point.y-ty);
        left=std::min(left,point.x-tx);
        right=std::max(right,point.x-tx);
      }
      /* Conservative padding preserves boundary candidates despite rounding
       * in face-center and edge-midpoint arithmetic. */
      constexpr float pad=0.0001f;
      if (hi < -pad || lo > 1.0f+pad || right < -pad || left > 1.0f+pad) continue;
      const int first = std::max(0, int(std::floor(std::clamp(lo, 0.0f, 1.0f)*size))-2)/32;
      const int last = std::min(size-1, int(std::ceil(std::clamp(hi, 0.0f, 1.0f)*size))+2)/32;
      if (entries + last - first + 1 > 4000000) { indexed = false; break; }
      for (int band = first; band <= last; ++band) {
        auto &bucket = index[band];
        const size_t old_capacity = bucket.capacity();
        if (bucket.size() == old_capacity) {
          const uint64_t desired = std::max<uint64_t>(1,uint64_t(old_capacity)*2);
          if (desired > capacity_limit || retained-old_capacity > capacity_limit-desired) {
            indexed = false; break;
          }
          try { bucket.reserve(size_t(desired)); }
          catch (const std::exception &) { indexed = false; break; }
          retained += bucket.capacity()-old_capacity;
          if (retained > capacity_limit) { indexed = false; break; }
        }
        bucket.push_back(fi);
      }
      if (!indexed) break;
      entries += last - first + 1;
    }
    if (indexed) {
      threading::parallel_for(IndexRange(band_count), 1, [&](const IndexRange bands) {
        for (const int band : bands) {
          raster_band(band * 32, std::min(size, (band + 1) * 32),
                      Span<int>(index[band].data(), index[band].size()), true);
        }
      });
    }
    else {
      index.clear();
      raster_band(0, size, {}, false);
    }
  }
  else {
    raster_band(0, size, {}, false);
  }
}

/* Pure geometry traversal; sampling policy owns all color access. */
template<typename UV, typename Coverage, typename Cancel, typename Prepare>
static void raster_geometry_band(const OffsetIndices<int> faces, const UV &uv,
                                 const int size, const int tx, const int ty,
                                 const int samples, const uint16_t full_mask,
                                 const Coverage &covered, std::atomic<bool> &failed,
                                 const Cancel &cancelled, const Prepare &prepare,
                                 const int row_begin, const int row_end,
                                 const Span<int> indexed_faces, const bool indexed)
{
  for (const int index : IndexRange(indexed ? indexed_faces.size() : faces.size())) {
    if (cancelled() || failed.load(std::memory_order_relaxed)) return;
    const int fi = indexed ? indexed_faces[index] : index;
    const IndexRange face = faces[fi];
    if (face.size() < 3) continue;
    float2 center(0.0f);
    for (int ci : face) center += uv[ci]/float(face.size());
    for (int local = 0; local < face.size(); local++) {
      if (cancelled() || failed.load(std::memory_order_relaxed)) return;
      const int ci = face.start()+local;
      const float2 a = center;
      const float2 b = (uv[ci]+uv[face.start()+(local+1)%face.size()])*0.5f;
      const float2 c = (uv[ci]+uv[face.start()+(local+face.size()-1)%face.size()])*0.5f;
      const float2 d = uv[ci];
      const float minx = std::min({a.x,b.x,c.x,d.x})-tx;
      const float maxx = std::max({a.x,b.x,c.x,d.x})-tx;
      const float miny = std::min({a.y,b.y,c.y,d.y})-ty;
      const float maxy = std::max({a.y,b.y,c.y,d.y})-ty;
      if (maxx < 0 || minx > 1 || maxy < 0 || miny > 1) continue;
      const int x0 = int(std::floor(std::clamp(minx,0.0f,1.0f)*size));
      const int x1 = std::min(size-1,int(std::ceil(std::clamp(maxx,0.0f,1.0f)*size)));
      const int y0 = std::max(row_begin, int(std::floor(std::clamp(miny,0.0f,1.0f)*size)));
      const int y1 = std::min(row_end-1,int(std::ceil(std::clamp(maxy,0.0f,1.0f)*size)));
      if (y0 > y1 || x0 > x1) continue;
      auto sample = prepare(ci);
      for (int y=y0;y<=y1;y++) for (int x=x0;x<=x1;x++) {
        if (x == x0 && cancelled()) return;
        const int index=y*size+x;
        if (covered[index] == full_mask) continue;
        for (int sy=0; sy<samples; sy++) {
          for (int sx=0; sx<samples; sx++) {
            const uint16_t bit = uint16_t(1u << (sy*samples+sx));
            if (covered[index] & bit) continue;
            float u,v;
            const double px = tx+(x+(sx+0.5)/samples)/size;
            const double py = ty+(y+(sy+0.5)/samples)/size;
            if (!inverse_patch(a,b,c,d,px,py,u,v)) continue;
            u=std::clamp(u,0.0f,1.0f);v=std::clamp(v,0.0f,1.0f);
            if (!sample(index,bit,u,v)) {
              failed.store(true, std::memory_order_relaxed);
              return;
            }

          }
        }
      }
    }
  }
}

enum class RasterFinalizeStatus { Success, Missing, Empty, CoverageMismatch, Cancelled, MarginFailed };
struct RasterFinalizeResult {
  RasterFinalizeStatus status;
  int painted;
};

/* No Blender context, reports, image IDs or publication authority. */
template<typename Cancel>
static RasterFinalizeResult raster_finalize_pixels(
    const bool missing, const Array<uint16_t> &covered,
    Array<uint16_t> (&extra_coverage)[3], const ColorPixelConsumer &consumer,
    float *const (&extra_data)[3], const int output_count,
    const int sample_count, const int pixels_num, const Cancel &cancelled)
{
  if (cancelled()) return {RasterFinalizeStatus::Cancelled,0};
  if (missing) return {RasterFinalizeStatus::Missing,0};
  int painted = 0;
  for (int i=0;i<pixels_num;++i) {
    if ((i & 65535) == 0 && cancelled()) return {RasterFinalizeStatus::Cancelled,0};
    if (covered[i]) ++painted;
    for (int j=0;j<output_count-1;++j) {
      if (covered[i] != extra_coverage[j][i]) return {RasterFinalizeStatus::CoverageMismatch,0};
    }
  }
  /* Empty sampled coverage is distinct from missing color or invalid geometry.
   * Callers decide whether to retain a transparent UDIM tile or reject it. */
  if (!painted) return {RasterFinalizeStatus::Empty,0};
  for (int i=0;i<pixels_num;++i) {
    if ((i & 65535) == 0 && cancelled()) return {RasterFinalizeStatus::Cancelled,0};
    consumer.finalize(i);
    for (int c=0;c<4;++c) {
      if (!std::isfinite(consumer.pixels[int64_t(i)*4+c])) return {RasterFinalizeStatus::Missing,0};
    }
    for (int j=0;j<output_count-1;++j) {
      ColorPixelConsumer{extra_data[j],extra_coverage[j].data(),sample_count}.finalize(i);
      for (int c=0;c<4;++c) {
        if (!std::isfinite(extra_data[j][int64_t(i)*4+c])) return {RasterFinalizeStatus::Missing,0};
      }
    }
  }
  return {RasterFinalizeStatus::Success,painted};
}

/* Shared deterministic four-neighbor margin, independent of image IDs.
 * Two reusable frontiers preserve the original first-writer order. */
template<typename Cancel>
static bool raster_expand_margin(Array<uint16_t> &covered, float *pixels,
                                 float *const (&extra_data)[3], const int output_count,
                                 const int size, const int pixels_num, const int margin,
                                 std::vector<int> &frontier, std::vector<int> &next,
                                 const Cancel &cancelled)
{
  if (cancelled()) return false;
  frontier.clear();
  next.clear();
  if (margin <= 0) return true;
  try {
    for (int i=0;i<pixels_num;++i) {
      if ((i & 65535) == 0 && cancelled()) return false;
      if (!covered[i]) continue;
      const int x=i%size,y=i/size;
      if ((x && !covered[i-1]) || (x+1<size && !covered[i+1]) ||
          (y && !covered[i-size]) || (y+1<size && !covered[i+size])) frontier.push_back(i);
    }
    for (int step=0;step<margin && !frontier.empty();++step) {
      if (cancelled()) return false;
      next.clear();
      size_t visited=0;
      for (int i:frontier) {
        if ((visited++ & 65535) == 0 && cancelled()) return false;
        const int x=i%size,y=i/size;
        const int neighbors[4]={x?i-1:-1,x+1<size?i+1:-1,y?i-size:-1,y+1<size?i+size:-1};
        for (int j:neighbors) {
          if (j<0 || covered[j]) continue;
          covered[j]=1;
          std::copy_n(pixels+int64_t(i)*4,4,pixels+int64_t(j)*4);
          for (int k=0;k<output_count-1;++k) {
            std::copy_n(extra_data[k]+int64_t(i)*4,4,extra_data[k]+int64_t(j)*4);
          }
          next.push_back(j);
        }
      }
      frontier.swap(next);
    }
  }
  catch (const std::exception &) { return false; }
  return !cancelled();
}

/* Publication boundary: caller must be on the main thread and own the images.
 * No notifier is sent for a tile belonging to an unpublished UDIM job. */
static void raster_release_written_image(Image *image, ImBuf *ibuf, void *lock)
{
  ibuf->userflags |= IB_BITMAPDIRTY;
  BKE_image_release_ibuf(image,ibuf,lock);
}

static void raster_publish_images(bContext *C, const Span<Image *> images, const bool adopt)
{
  for (Image *image : images) {
    if (adopt) {
      id_us_min(&image->id);
      id_fake_user_set(&image->id);
    }
    WM_event_add_notifier(C,NC_IMAGE|NA_ADDED,image);
  }
}

/* Job-local scratch. Every tile resets contents before any raster worker starts.
 * Direct image mode keeps only coverage arrays, not redundant staging pixels. */
struct RasterScratch {
  std::vector<std::vector<int>> regional_index;
  std::vector<int> margin_frontier;
  std::vector<int> margin_next;
  Array<float> staging;
  Array<uint16_t> covered;
  Array<float> extra_pixels[3];
  Array<uint16_t> extra_coverage[3];
  uint64_t retained_bytes() const
  {
    uint64_t bytes = uint64_t(staging.size())*sizeof(float) +
                     uint64_t(covered.size())*sizeof(uint16_t);
    for (int i=0;i<3;++i) {
      bytes += uint64_t(extra_pixels[i].size())*sizeof(float) +
               uint64_t(extra_coverage[i].size())*sizeof(uint16_t);
    }
    bytes += (uint64_t(margin_frontier.capacity())+margin_next.capacity())*sizeof(int);
    bytes += uint64_t(regional_index.capacity())*sizeof(std::vector<int>);
    for (const auto &band : regional_index) bytes += uint64_t(band.capacity())*sizeof(int);
    return bytes;
  }
  template<typename T>
  static void reset(Array<T> &buffer, const int64_t count)
  {
    if (buffer.size() != count) buffer = Array<T>(count, T(0));
    else std::fill(buffer.begin(),buffer.end(),T(0));
  }
};

/* Context-free sampling adapter shared by synchronous and future staged jobs. */
static bool raster_sample_owned(const RasterColor &color, const int ci,
                                const int index, const uint16_t bit,
                                const float u, const float v,
                                const ColorPixelConsumer &consumer,
                                float *const (&extra_data)[3],
                                Array<uint16_t> (&extra_coverage)[3],
                                const int output_count, const int sample_count)
{
  float values[4][4];
  for (int k=0;k<output_count;++k) {
    const auto &owned = color.patches[size_t(k)*color.corners+ci];
    if (!bke::multires_layers::polypaint_owned_bake_patch_sample(owned,u,v,values[k])) return false;
    for (float value : values[k]) if (!std::isfinite(value)) return false;
  }
  consumer.accumulate(index,bit,values[0]);
  for (int k=1;k<output_count;++k) {
    ColorPixelConsumer{extra_data[k-1],extra_coverage[k-1].data(),sample_count}.accumulate(index,bit,values[k]);
  }
  return true;
}

/* Owned-only raster stage: no Blender context, RNA, mesh or image access.
 * Caller initializes coverage and pixel buffers and retains them until join. */
template<typename UV, typename Cancel>
static void raster_owned_tile(const OffsetIndices<int> faces, const UV &uv,
                              const RasterColor &color, const RasterSettings &settings,
                              const int tile, const ColorPixelConsumer &consumer,
                              float *const (&extra_data)[3], RasterScratch &scratch,
                              std::atomic<bool> &failed, const Cancel &cancelled)
{
  const int size = settings.resolution;
  const int samples = settings.samples;
  const int sample_count = samples*samples;
  const uint16_t full_mask = uint16_t((1u << sample_count)-1u);
  const int tx = (tile-1001)%10, ty = (tile-1001)/10;
  const auto prepare = [&](const int ci) {
    return [&,ci](int index,uint16_t bit,float u,float v) {
      return raster_sample_owned(color,ci,index,bit,u,v,consumer,extra_data,
                                 scratch.extra_coverage,color.outputs,sample_count);
    };
  };
  const auto band = [&](int begin,int end,Span<int> indexed_faces,bool indexed) {
    raster_geometry_band(faces,uv,size,tx,ty,samples,full_mask,scratch.covered,
                         failed,cancelled,prepare,begin,end,indexed_faces,indexed);
  };
  raster_dispatch_bands(faces,uv,size,tx,ty,settings.regional,scratch.regional_index,cancelled,band);
}

/* Finalization is independent of publication and works on job-owned staging. */
template<typename Cancel>
static RasterFinalizeResult raster_finish_tile(
    const bool missing, RasterScratch &scratch, const RasterSettings &settings,
    const ColorPixelConsumer &consumer, float *pixels, float *const (&extra_data)[3],
    const int output_count, const Cancel &cancelled)
{
  const int size = settings.resolution;
  const int pixels_num = size*size;
  const int sample_count = settings.samples*settings.samples;
  const RasterFinalizeResult result = raster_finalize_pixels(
      missing,scratch.covered,scratch.extra_coverage,consumer,extra_data,
      output_count,sample_count,pixels_num,cancelled);
  if (result.status != RasterFinalizeStatus::Success) return result;
  if (!raster_expand_margin(scratch.covered,pixels,extra_data,output_count,size,pixels_num,
                            settings.margin,scratch.margin_frontier,scratch.margin_next,cancelled)) {
    return {cancelled() ? RasterFinalizeStatus::Cancelled : RasterFinalizeStatus::MarginFailed,0};
  }
  if (cancelled()) return {RasterFinalizeStatus::Cancelled,0};
  return result;
}

/* Single-slot staged job. Producer and main-thread consumer must serialize
 * access to scratch; no next tile until the current result is acknowledged.
 * This type does not start threads or own Blender IDs. */
struct StagedRasterJob {
  RasterGeometry geometry;
  RasterColor color;
  RasterSettings settings{};
  RasterScratch scratch;
  BakeControl control;
  std::vector<int> tiles;
  uint64_t scratch_budget = 0;
  size_t next_tile = 0;
  enum class Slot { Idle, Computing, Ready, Copying, Failed, Cancelled, Done };
  std::atomic<Slot> slot{Slot::Idle};
  enum class Failure { None, Raster, Copy, Publication, Exception };
  std::atomic<Failure> failure{Failure::None};
  void record_failure(const Failure reason)
  {
    Failure expected=Failure::None;
    failure.compare_exchange_strong(expected,reason);
  }
  std::mutex slot_mutex;
  std::condition_variable slot_changed;

  void set_slot(const Slot value)
  {
    { std::lock_guard<std::mutex> lock(slot_mutex); slot.store(value); }
    slot_changed.notify_all();
  }

  void request_stop()
  {
    { std::lock_guard<std::mutex> lock(slot_mutex);
      if (control.phase.load()==BakeControl::Phase::Finished) return;
      control.stop.store(true);
    }
    slot_changed.notify_all();
  }

  /* Main-thread cancellation or failed-copy path. Never release scratch here:
   * the WM producer may still be executing parallel raster tasks. */
  void reject_copy()
  {
    if (!control.cancelled()) record_failure(Failure::Copy);
    request_stop();
  }

  /* Main-thread terminal transition, only after producer join and after
   * all ready-buffer reads have ended. Done means copied, not published. */
  bool ready_to_publish()
  {
    std::lock_guard<std::mutex> lock(slot_mutex);
    return slot.load()==Slot::Done && !control.cancelled() &&
           failure.load()==Failure::None && next_tile==tiles.size();
  }

  bool finish_after_join(const bool published)
  {
    std::lock_guard<std::mutex> lock(slot_mutex);
    const Slot current=slot.load();
    if (control.phase.load()==BakeControl::Phase::Finished) return published;
    if (published && current==Slot::Done && !control.cancelled() &&
        next_tile==tiles.size()) {
      control.active_tile.store(0);
      control.phase.store(BakeControl::Phase::Finished);
      return true;
    }
    control.active_tile.store(0);
    const bool stopped=failure.load()==Failure::None &&
        (control.cancelled() || current==Slot::Cancelled);
    slot.store(stopped ? Slot::Cancelled : Slot::Failed);
    control.phase.store(stopped ? BakeControl::Phase::Cancelled : BakeControl::Phase::Failed);
    return false;
  }

  /* Called by the producer only. No Blender API is allowed here. */
  template<typename Stop, typename Progress>
  void run_producer(const Stop &external_stop, const Progress &progress)
  {
    const auto producer_thread=std::this_thread::get_id();
    const auto cancelled = [&]() {
      if (std::this_thread::get_id()==producer_thread && external_stop()) control.stop.store(true);
      return control.cancelled();
    };
    for (;;) {
      progress();
      if (!compute_next(cancelled)) return;
      std::unique_lock<std::mutex> lock(slot_mutex);
      /* WM kill joins before its main-thread callbacks. Never depend on
       * those callbacks to wake a producer awaiting a tile copy. */
      while (!cancelled() && (slot.load()==Slot::Ready || slot.load()==Slot::Copying)) {
        slot_changed.wait_for(lock,std::chrono::milliseconds(25));
        progress();
      }
      if (cancelled()) {
        slot.store(Slot::Cancelled);
        lock.unlock();
        slot_changed.notify_all();
        return;
      }
      if (slot.load()!=Slot::Idle) return;
    }
  }
  RasterFinalizeResult result{RasterFinalizeStatus::Cancelled,0};

  template<typename Cancel>
  bool compute_next(const Cancel &cancelled)
  {
    Slot expected = Slot::Idle;
    if (!slot.compare_exchange_strong(expected,Slot::Computing)) return false;
    const auto fail = [&]() {
      control.active_tile.store(0);
      const bool stopped=cancelled();
      if (!stopped) record_failure(Failure::Raster);
      set_slot(stopped ? Slot::Cancelled : Slot::Failed);
      return false;
    };
    if (cancelled()) return fail();
    if (next_tile == tiles.size()) { set_slot(Slot::Done); return false; }
    const int size = settings.resolution, outputs = color.outputs;
    if (size<64 || size>16384 || settings.samples<1 || settings.samples>4 ||
        settings.margin<0 || settings.margin>64 || outputs<1 || outputs>4 ||
        color.corners<1 || size_t(color.corners)!=geometry.uv.size() ||
        color.patches.size()!=size_t(color.corners)*outputs ||
        geometry.offsets.empty() || geometry.offsets.front()!=0 ||
        geometry.offsets.back()!=color.corners ||
        tiles[next_tile]<1001 || tiles[next_tile]>2000) return fail();
    const int pixels = size*size;
    const uint64_t estimate = uint64_t(pixels)*(64+uint64_t(outputs-1)*32)+(64ull<<20);
    if (estimate>scratch_budget) return fail();
    control.active_tile.store(tiles[next_tile]);
    control.phase.store(BakeControl::Phase::Raster);
    try {
      RasterScratch::reset(scratch.staging,int64_t(pixels)*4);
      RasterScratch::reset(scratch.covered,pixels);
      float *extra[3]={};
      for (int i=0;i<3;++i) {
        RasterScratch::reset(scratch.extra_pixels[i],i<outputs-1 ? int64_t(pixels)*4 : 0);
        RasterScratch::reset(scratch.extra_coverage[i],i<outputs-1 ? pixels : 0);
        if (i<outputs-1) extra[i]=scratch.extra_pixels[i].data();
      }
      const ColorPixelConsumer consumer{scratch.staging.data(),scratch.covered.data(),
                                        settings.samples*settings.samples};
      const OffsetIndices<int> faces(Span<int>(geometry.offsets.data(),geometry.offsets.size()));
      const auto uv = VArray<float2>::from_span(Span<float2>(geometry.uv.data(),geometry.uv.size()));
      std::atomic<bool> failed{false};
      raster_owned_tile(faces,uv,color,settings,tiles[next_tile],consumer,extra,scratch,failed,cancelled);
      result=raster_finish_tile(failed.load(),scratch,settings,consumer,scratch.staging.data(),
                                extra,outputs,cancelled);
      if (result.status==RasterFinalizeStatus::Empty) {
        std::fill_n(scratch.staging.data(),int64_t(pixels)*4,0.0f);
        for (int i=0;i<outputs-1;++i) {
          std::fill_n(extra[i],int64_t(pixels)*4,0.0f);
        }
      }
      if ((result.status!=RasterFinalizeStatus::Success &&
           result.status!=RasterFinalizeStatus::Empty) || cancelled() ||
          scratch.retained_bytes()>scratch_budget) return fail();
    }
    catch (const std::exception &) { record_failure(Failure::Exception); return fail(); }
    set_slot(Slot::Ready);
    return true;
  }
  /* Consumer calls only after successful main-thread copy; worker is joined
   * or waiting on the slot. Ready pixels must not be accessed after this call. */
  bool begin_copy()
  {
    std::lock_guard<std::mutex> lock(slot_mutex);
    if (control.cancelled() || slot.load()!=Slot::Ready) return false;
    slot.store(Slot::Copying);
    return true;
  }

  bool acknowledge_copy()
  {
    std::unique_lock<std::mutex> lock(slot_mutex);
    if (slot.load()!=Slot::Copying) return false;
    if (control.cancelled()) {
      slot.store(Slot::Cancelled);
      lock.unlock();
      slot_changed.notify_all();
      return false;
    }
    ++next_tile;
    control.completed_tiles.fetch_add(1);
    const bool done=next_tile==tiles.size();
    if (done) control.phase.store(BakeControl::Phase::Publication);
    slot.store(done ? Slot::Done : Slot::Idle);
    lock.unlock();
    slot_changed.notify_all();
    return true;
  }
};

/* WM custom-data owner. Only the main thread may mutate image ownership.
 * WM must have returned from the producer callback before destroying this
 * object. Images remain private until the future completed callback commits. */
struct StagedRasterWMJob {
  StagedRasterJob raster;
  Main *bmain = nullptr;
  Image *images[4] = {};
  unsigned int image_uids[4] = {};
  bool owns_live(const int i) const
  {
    if (!bmain || i<0 || i>=4 || !images[i] || !image_uids[i]) return false;
    for (const Image &image : bmain->images) {
      if (&image==images[i] && image.id.session_uid==image_uids[i]) return true;
    }
    return false;
  }
  wmWindowManager *locked_wm = nullptr;
  bool published = false;
  bool previous_break = false;
  uint64_t identity = 0;

  /* Main-thread only, after producer return, or before enqueue.
   * Clear each ownership entry before freeing; repeated rollback is harmless. */
  void rollback_images()
  {
    if (published || !bmain) return;
    for (int i=0;i<4;++i) {
      Image *owned=owns_live(i) ? images[i] : nullptr;
      images[i]=nullptr;
      image_uids[i]=0;
      if (owned && ID_REAL_USERS(&owned->id)==1) BKE_id_free(bmain,owned);
    }
  }

  ~StagedRasterWMJob()
  {
    rollback_images();
  }
};

static uint64_t staged_job_identity=0; /* main-thread only */
static StagedRasterWMJob *active_staged_job=nullptr; /* main-thread only */
static uint64_t staged_terminal_identity=0;
static bool staged_terminal_success=false;
static StagedRasterJob::Failure staged_terminal_failure=StagedRasterJob::Failure::None;
static int staged_terminal_completed=0;
static int staged_terminal_total=0;

static void staged_raster_wm_free(void *data)
{
  auto *owner=static_cast<StagedRasterWMJob *>(data);
  wmWindowManager *wm=owner->locked_wm;
  const bool previous_break=owner->previous_break;
  if (!owner->published) {
    owner->raster.finish_after_join(false);
    owner->rollback_images();
  }
  if (active_staged_job==owner) {
    staged_terminal_identity=owner->identity;
    staged_terminal_success=owner->published;
    staged_terminal_failure=owner->raster.failure.load();
    staged_terminal_completed=owner->raster.control.completed_tiles.load();
    staged_terminal_total=owner->raster.control.total_tiles.load();
    active_staged_job=nullptr;
  }
  delete owner;
  if (wm) {
    G.is_rendering=false;
    G.is_break=previous_break;
    WM_locked_interface_set(wm,false);
  }
  WM_main_add_notifier(NC_IMAGE,nullptr);
}

/* Main-thread only. Ready scratch remains immutable until acknowledgement.
 * Copy one destination at a time to avoid holding multiple image locks.
 * Partial copies are private to the owner and must be rolled back on failure. */
static bool staged_copy_ready_tile(StagedRasterWMJob &owner)
{
  auto &job=owner.raster;
  if (owner.published || job.slot.load()!=StagedRasterJob::Slot::Copying ||
      job.control.cancelled()) return false;
  const int tile=job.control.active_tile.load();
  const int size=job.settings.resolution;
  const int outputs=job.color.outputs;
  if (tile<1001 || tile>2000 || size<64 || size>16384 || outputs<1 || outputs>4) return false;
  const int64_t count=int64_t(size)*size*4;
  for (int i=0;i<outputs;++i) {
    if (job.control.cancelled()) return false;
    Image *image=owner.images[i];
    const auto &pixels=i==0 ? job.scratch.staging : job.scratch.extra_pixels[i-1];
    if (!owner.owns_live(i) || image->source!=IMA_SRC_TILED || !BKE_image_get_tile(image,tile) ||
        pixels.size()!=count) return false;
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile=tile;
    void *lock=nullptr;
    ImBuf *ibuf=BKE_image_acquire_ibuf(image,&user,&lock);
    struct BufferRelease {
      Image *image;
      ImBuf *ibuf;
      void *lock;
      ~BufferRelease() { BKE_image_release_ibuf(image,ibuf,lock); }
    } release{image,ibuf,lock};
    if (!ibuf || ibuf->x!=size || ibuf->y!=size ||
        (ibuf->channels!=0 && ibuf->channels!=4) || !ibuf->float_buffer.data) return false;
    float *dst=ibuf->float_data_for_write();
    if (!dst) return false;
    for (int64_t offset=0;offset<count;offset+=65536) {
      if (job.control.cancelled()) return false;
      const int64_t length=std::min<int64_t>(65536,count-offset);
      std::copy_n(pixels.data()+offset,length,dst+offset);
    }
    ibuf->userflags |= IB_BITMAPDIRTY;
  }
  return !job.control.cancelled();
}

/* WM timer_step, main thread only. Acknowledge only after every output
 * of this tile has been copied and all image locks have been released.
 * On failure the producer must stop, never reuse the rejected slot. */
static void staged_raster_wm_timer_step(void *data)
{
  auto &owner=*static_cast<StagedRasterWMJob *>(data);
  auto &job=owner.raster;
  if (G.is_break) {
    job.request_stop();
    return;
  }
  if (job.slot.load()!=StagedRasterJob::Slot::Ready || job.control.cancelled()) return;
  try {
    if (!job.begin_copy() || !staged_copy_ready_tile(owner) || !job.acknowledge_copy()) {
      job.reject_copy();
    }
  }
  catch (const std::exception &) {
    job.reject_copy();
  }
}

/* WM owns the producer thread. No context, operator, image or mesh ID is
 * accessed by this callback. Registration is deferred until the main-thread
 * Ready-slot consumer and rollback callbacks exist. */
static void staged_raster_wm_start(void *data, wmJobWorkerStatus *status)
{
  auto &job = static_cast<StagedRasterWMJob *>(data)->raster;
  try {
    /* Worker owns WM progress writes. The main-thread consumer publishes
     * acknowledged tile counts atomically. Reserve final progress for Done. */
    int last_completed=-1;
    const auto progress = [&]() {
      const int total=job.control.total_tiles.load();
      const int completed=job.control.completed_tiles.load();
      if (completed!=last_completed && total>0) {
        status->progress=std::min(0.99f,float(completed)/float(total));
        status->do_update=true;
        last_completed=completed;
      }
    };
    /* Global break is bridged by the main-thread timer and modal handler.
     * Keep native WM stop polling for kill/join, which precedes callbacks. */
    job.run_producer([&]() { return status->stop; },progress);
  }
  catch (const std::exception &) {
    job.record_failure(StagedRasterJob::Failure::Exception);
    job.set_slot(StagedRasterJob::Slot::Failed);
  }
  if (job.slot.load()!=StagedRasterJob::Slot::Done || job.control.cancelled() ||
      status->stop) {
    status->stop=true;
  }
  else {
    /* All tiles copied; actual image publication is still pending. */
    status->progress=0.99f;
  }
  status->do_update=true;
}

/* WM canceled callback runs after the producer returns (or kill joins it).
 * It must not publish images; the future owner wrapper performs rollback. */
/* Main-thread completion callback, after producer return. No context or
 * operator pointer is retained across the asynchronous boundary. */
static void staged_raster_wm_completed(void *data)
{
  auto &owner=*static_cast<StagedRasterWMJob *>(data);
  auto &job=owner.raster;
  if (owner.published) return;
  if (G.is_break) job.request_stop();
  const int outputs=job.color.outputs;
  bool valid=owner.bmain && outputs>=1 && outputs<=4 &&
      job.control.completed_tiles.load()==int(job.tiles.size());
  for (int i=0;valid && i<outputs;++i) {
    Image *image=owner.images[i];
    valid=owner.owns_live(i) && image->source==IMA_SRC_TILED && ID_REAL_USERS(&image->id)==1;
    for (const int tile : job.tiles) {
      if (!valid || !BKE_image_get_tile(image,tile)) { valid=false; break; }
    }
  }
  if (!valid && !job.control.cancelled()) job.record_failure(StagedRasterJob::Failure::Publication);
  if (!valid || !job.ready_to_publish()) {
    if (!job.control.cancelled()) job.record_failure(StagedRasterJob::Failure::Publication);
    job.finish_after_join(false);
    owner.rollback_images();
    return;
  }
  /* Producer has returned and all tile copies were acknowledged.
   * Release owned source payloads before notifying image observers.
   * Keep output count, tile list and terminal diagnostics intact. */
  std::vector<float2>().swap(job.geometry.uv);
  std::vector<int>().swap(job.geometry.offsets);
  std::vector<OwnedColorPatch>().swap(job.color.patches);
  /* Commit all ownership changes before notifying observers. */
  for (int i=0;i<outputs;++i) {
    id_us_min(&owner.images[i]->id);
    id_fake_user_set(&owner.images[i]->id);
  }
  owner.published=true;
  /* Main-thread commit is complete; only now expose the terminal state. */
  job.finish_after_join(true);
  for (int i=0;i<outputs;++i) {
    WM_main_add_notifier(NC_IMAGE|NA_ADDED,owner.images[i]);
  }
}

static void staged_raster_wm_canceled(void *data)
{
  auto &owner=*static_cast<StagedRasterWMJob *>(data);
  auto &job=owner.raster;
  job.request_stop();
  job.finish_after_join(false);
  owner.rollback_images();
}

/* Experimental registration adapter. Ownership transfers only on success.
 * No operator lifetime is retained. Caller must prepare and allocate first. */
static bool enqueue_staged_udim_job(bContext *C, StagedRasterWMJob *owner)
{
  if (active_staged_job || !owner || !owner->bmain || owner->published ||
      owner->raster.slot.load()!=StagedRasterJob::Slot::Idle ||
      owner->raster.control.phase.load()!=BakeControl::Phase::Allocation ||
      owner->raster.control.cancelled()) return false;
  auto *wm=CTX_wm_manager(C);
  auto *window=CTX_wm_window(C);
  auto *scene=CTX_data_scene(C);
  if (!wm || !window || !scene || G.is_rendering || WM_jobs_has_running(wm) ||
      WM_jobs_test(wm,scene,WM_JOB_TYPE_OBJECT_BAKE_TEXTURE)) return false;
  for (int i=0;i<owner->raster.color.outputs;++i) {
    if (!owner->owns_live(i)) return false;
  }
  wmJob *wm_job=WM_jobs_get(wm,window,scene,"Baking Polypaint UDIM...",
      WM_JOB_EXCL_RENDER|WM_JOB_PROGRESS,WM_JOB_TYPE_OBJECT_BAKE_TEXTURE);
  if (!wm_job) return false;
  WM_jobs_customdata_set(wm_job,owner,staged_raster_wm_free);
  WM_jobs_timer(wm_job,0.2,NC_IMAGE,NC_IMAGE,staged_raster_wm_timer_step);
  WM_jobs_callbacks_ex(wm_job,staged_raster_wm_start,nullptr,nullptr,nullptr,
                       staged_raster_wm_completed,staged_raster_wm_canceled);
  owner->previous_break=G.is_break;
  G.is_break=false;
  owner->locked_wm=wm;
  G.is_rendering=true;
  WM_locked_interface_set_with_flags(wm,REGION_DRAW_LOCK_RENDER);
  owner->identity=++staged_job_identity;
  active_staged_job=owner;
  WM_jobs_start(wm,wm_job);
  return true;
}

static wmOperatorStatus bake_tile(bContext *C, wmOperator *op, const int tile,
                                  const Span<Image *> destinations = {},
                                  BakeControl *control = nullptr,
                                  const RasterSettings *captured = nullptr,
                                  const RasterGeometry *geometry = nullptr,
                                  const RasterColor *color = nullptr,
                                  RasterScratch *shared_scratch = nullptr,
                                  PolypaintBakeOutputs *handoff = nullptr)
{
  if (handoff && (handoff->count || !destinations.is_empty())) return OPERATOR_CANCELLED;
  const RasterSettings settings = captured ? *captured : capture_raster_settings(op);
  const auto cancelled = [&]() { return control && control->cancelled(); };
  if (cancelled()) return OPERATOR_CANCELLED;
  Object *object = CTX_data_active_object(C);
  if (!object || object->type != OB_MESH || object->mode != OB_MODE_OBJECT) {
    BKE_report(op->reports, RPT_ERROR, "Select a mesh in Object Mode before baking Polypaint");
    return OPERATOR_CANCELLED;
  }
  Mesh &mesh = *id_cast<Mesh *>(object->data);
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires) {
      if (mmd) {
        BKE_report(op->reports, RPT_ERROR, "Use exactly one Multires modifier");
        return OPERATOR_CANCELLED;
      }
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
    }
  }
  if (!mmd) return OPERATOR_CANCELLED;
  char attribute[256], uv_name[256];
  RNA_string_get(op->ptr, "attribute", attribute);
  RNA_string_get(op->ptr, "uv_map", uv_name);
  if (!attribute[0]) {
    BLI_strncpy(attribute, mmd->sculpt_color_attribute, sizeof(attribute));
  }
  if (!attribute[0]) {
    BKE_report(op->reports, RPT_ERROR, "Enter the Polypaint Color Attribute name");
    return OPERATOR_CANCELLED;
  }
  char attributes[4][256] = {};
  BLI_strncpy(attributes[0], attribute, sizeof(attributes[0]));
  int output_count = 1;
  for (const char *property : {"attribute_2", "attribute_3", "attribute_4"}) {
    char name[256];
    RNA_string_get(op->ptr, property, name);
    if (!name[0]) continue;
    for (int i=0; i<output_count; ++i) {
      if (std::strcmp(attributes[i], name) == 0) {
        BKE_report(op->reports, RPT_ERROR, "Duplicate Polypaint attribute");
        return OPERATOR_CANCELLED;
      }
    }
    BLI_strncpy(attributes[output_count++], name, sizeof(attributes[0]));
  }
  if (color && (color->corners != mesh.corners_num || color->outputs != output_count)) return OPERATOR_CANCELLED;
  if (!destinations.is_empty()) {
    if (destinations.size() != output_count) return OPERATOR_CANCELLED;
    for (Image *destination : destinations) {
      if (!destination || destination->source != IMA_SRC_TILED ||
          !BKE_image_get_tile(destination, tile)) return OPERATOR_CANCELLED;
    }
  }
  if (!geometry && !resolve_uv_name(mesh, uv_name)) {
    BKE_report(op->reports, RPT_ERROR, "No valid UV map selected");
    return OPERATOR_CANCELLED;
  }
  const bke::AttributeAccessor attrs = mesh.attributes();
  VArray<float2> uv;
  if (geometry) {
    uv=VArray<float2>::from_span(Span<float2>(geometry->uv.data(),geometry->uv.size()));
  }
  else {
    const auto lookup=attrs.lookup<float2>(uv_name,bke::AttrDomain::Corner);
    if (!lookup) {
      BKE_report(op->reports,RPT_ERROR,"UV map not found; enter its exact name");
      return OPERATOR_CANCELLED;
    }
    uv=*lookup;
  }
  if (!uv || uv.size() != mesh.corners_num) {
    BKE_report(op->reports, RPT_ERROR, "UV map not found; enter its exact name");
    return OPERATOR_CANCELLED;
  }
  for (int i = 0; i < mesh.corners_num; i++) {
    if (!std::isfinite(uv[i].x) || !std::isfinite(uv[i].y)) {
      BKE_report(op->reports, RPT_ERROR, "UV map contains non-finite coordinates");
      return OPERATOR_CANCELLED;
    }
  }
  const int size = settings.resolution;
  const int tx = (tile-1001)%10, ty = (tile-1001)/10;
  /* POLYPAINT_UV_AA_V02: ownership tracked per subpixel, including patch seams. */
  const int samples = settings.samples;
  const int sample_count = samples * samples;
  const uint16_t full_mask = uint16_t((1u << sample_count) - 1u);
  /* Conservative peak estimate: accumulator, output, coverage, margin
   * frontiers (including vector growth), regional index and reserve.
   * Admission is not a process-wide allocation guarantee. */
  const uint64_t pixel_count = uint64_t(size) * uint64_t(size);
  const uint64_t estimated_bytes = pixel_count * (64 + uint64_t(output_count-1)*32) + (64ull << 20);
  const uint64_t budget = geometry ? geometry->admission_budget : raster_memory_budget();
  if (estimated_bytes > budget ||
      (shared_scratch && shared_scratch->retained_bytes() > estimated_bytes)) {
    BKE_report(op->reports, RPT_ERROR, "Polypaint bake exceeds conservative available memory budget");
    return OPERATOR_CANCELLED;
  }
  const int pixels_num = size*size;
  const bool direct = settings.direct;
  Image *image = nullptr;
  ImBuf *ibuf = nullptr;
  void *lock = nullptr;
  float *image_pixels = nullptr;
  const auto discard_output = [&]() {
    if (image) {
      if (ibuf || lock) BKE_image_release_ibuf(image, ibuf, lock);
      if (destinations.is_empty()) BKE_id_free(CTX_data_main(C), image);
      image = nullptr;
    }
  };
  const auto create_output = [&]() {
    char name[128];
    std::snprintf(name,sizeof(name),"PolypaintBake.%d",tile);
    const float clear[4]={0,0,0,0};
    image=destinations.is_empty() ?
        BKE_image_add_generated(CTX_data_main(C),size,size,name,32,1,IMA_GENTYPE_BLANK,clear,false,false,false) :
        destinations[0];
    if (!image) return false;
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile = tile;
    ibuf=BKE_image_acquire_ibuf(image,destinations.is_empty() ? nullptr : &user,&lock);
    if (!ibuf || ibuf->x != size || ibuf->y != size ||
        (ibuf->channels != 0 && ibuf->channels != 4) || !ibuf->float_buffer.data || !(image_pixels=ibuf->float_data_for_write())) {
      discard_output();
      return false;
    }
    return true;
  };
  RasterScratch local_scratch;
  RasterScratch &scratch = shared_scratch ? *shared_scratch : local_scratch;
  auto &staging = scratch.staging;
  auto &covered = scratch.covered;
  auto &extra_pixels = scratch.extra_pixels;
  auto &extra_coverage = scratch.extra_coverage;
  RasterScratch::reset(staging,direct ? 0 : int64_t(pixels_num)*4);
  RasterScratch::reset(covered,pixels_num);
  for (int i=0;i<3;++i) {
    RasterScratch::reset(extra_coverage[i],i<output_count-1 ? pixels_num : 0);
    RasterScratch::reset(extra_pixels[i],!direct && i<output_count-1 ? int64_t(pixels_num)*4 : 0);
  }
  Image *extra_images[3] = {};
  ImBuf *extra_ibufs[3] = {};
  void *extra_locks[3] = {};
  float *extra_data[3] = {};
  const auto discard_extras = [&]() {
    for (int i=0;i<output_count-1;++i) {
      if (!extra_images[i]) continue;
      if (extra_ibufs[i] || extra_locks[i]) BKE_image_release_ibuf(extra_images[i],extra_ibufs[i],extra_locks[i]);
      if (destinations.is_empty()) BKE_id_free(CTX_data_main(C),extra_images[i]);
      extra_images[i]=nullptr;
    }
  };
  struct TileRollback {
    const decltype(discard_output) &primary;
    const decltype(discard_extras) &extras;
    bool committed = false;
    ~TileRollback() { if (!committed) { extras(); primary(); } }
  } rollback{discard_output,discard_extras};
  if (direct && !create_output()) return OPERATOR_CANCELLED;
  float *pixels = direct ? image_pixels : staging.data();
  if (direct) std::fill_n(pixels, int64_t(pixels_num)*4, 0.0f);
  const ColorPixelConsumer consumer{pixels, covered.data(), sample_count};
  const auto create_extra = [&](const int i) {
    char name[128];
    std::snprintf(name,sizeof(name),"PolypaintBake.%d.%s",tile,attributes[i+1]);
    const float clear[4]={0,0,0,0};
    extra_images[i]=destinations.is_empty() ?
        BKE_image_add_generated(CTX_data_main(C),size,size,name,32,1,IMA_GENTYPE_BLANK,clear,false,false,false) :
        destinations[i+1];
    if (!extra_images[i]) return false;
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile = tile;
    extra_ibufs[i]=BKE_image_acquire_ibuf(extra_images[i],destinations.is_empty() ? nullptr : &user,&extra_locks[i]);
    ImBuf *extra=extra_ibufs[i];
    return extra && extra->x == size && extra->y == size &&
           (extra->channels == 0 || extra->channels == 4) && extra->float_buffer.data && (extra_data[i]=extra->float_data_for_write());
  };
  for (int i=0;i<output_count-1;++i) {
    if (direct) {
      if (!create_extra(i)) {
        discard_extras();
        discard_output();
        return OPERATOR_CANCELLED;
      }
      std::fill_n(extra_data[i],int64_t(pixels_num)*4,0.0f);
    }
    else {
      extra_data[i]=extra_pixels[i].data();
    }
  }
  const OffsetIndices<int> faces = geometry ?
      OffsetIndices<int>(Span<int>(geometry->offsets.data(), geometry->offsets.size())) : mesh.faces();
  const bool grouped = output_count > 1 || settings.grouped;
  const bool prepared = color || grouped || settings.prepared;
  std::mutex patch_prepare_mutex;
  std::atomic<bool> failed{false};
  const auto prepare = [&](const int ci) {
    struct PatchState {
      bke::multires_layers::PolypaintBakePatch patch;
      bke::multires_layers::PolypaintBakePatch extras[3];
    };
    PatchState state;
    if (prepared && !color) {
      std::lock_guard<std::mutex> guard(patch_prepare_mutex);
      state.patch = bke::multires_layers::polypaint_bake_patch_prepare(*mmd,mesh,attribute,ci);
      for (int i=1;i<output_count;++i) {
        state.extras[i-1] = bke::multires_layers::polypaint_bake_patch_prepare(*mmd,mesh,attributes[i],ci);
      }
    }
    return [&, ci, state](int index, uint16_t bit, float u, float v) {
      float rgba[4];
      bool missing = false;
      if (color) {
        return raster_sample_owned(*color,ci,index,bit,u,v,consumer,extra_data,
                                   extra_coverage,output_count,sample_count);
      }
      if (grouped) {
        ColorPatchConsumer entries[4] = {{consumer, &state.patch}};
        for (int i=1;i<output_count;++i) {
          entries[i]={{extra_data[i-1],extra_coverage[i-1].data(),sample_count},&state.extras[i-1]};
        }
        return sample_color_group(Span<ColorPatchConsumer>(entries,output_count),index,bit,u,v);
      }
      if (!(prepared ? bke::multires_layers::polypaint_bake_patch_sample(state.patch,u,v,rgba) :
          bke::multires_layers::polypaint_sample_with_base(*mmd,mesh,attribute,ci,u,v,rgba))) return false;
      for (float v : rgba) if (!std::isfinite(v)) return false;
      float extra_rgba[3][4];
      for (int i=1;i<output_count;++i) {
        if (!(prepared ? bke::multires_layers::polypaint_bake_patch_sample(
                            state.extras[i-1],u,v,extra_rgba[i-1]) :
                        bke::multires_layers::polypaint_sample_with_base(
                            *mmd,mesh,attributes[i],ci,u,v,extra_rgba[i-1]))) return false;
        for (const float value : extra_rgba[i-1]) if (!std::isfinite(value)) return false;
      }
      consumer.accumulate(index,bit,rgba);
      for (int i=1;i<output_count;++i) {
        ColorPixelConsumer{extra_data[i-1],extra_coverage[i-1].data(),sample_count}
            .accumulate(index,bit,extra_rgba[i-1]);
      }
      return true;
    };
  };
  const auto raster_band = [&](int row_begin,int row_end,Span<int> indexed_faces,bool indexed) {
    raster_geometry_band(faces,uv,size,tx,ty,samples,full_mask,covered,failed,cancelled,prepare,
                         row_begin,row_end,indexed_faces,indexed);
  };
  if (color && geometry) {
    raster_owned_tile(faces,uv,*color,settings,tile,consumer,extra_data,scratch,failed,cancelled);
  }
  else {
    raster_dispatch_bands(faces, uv, size, tx, ty, prepared && settings.regional, scratch.regional_index, cancelled, raster_band);
  }
  const auto abort_cancelled = [&]() {
    if (!cancelled()) return false;
    discard_extras();
    discard_output();
    BKE_report(op->reports, RPT_INFO, "Polypaint baking cancelled");
    return true;
  };
  if (abort_cancelled()) return OPERATOR_CANCELLED;
  const RasterFinalizeResult finalized = raster_finish_tile(
      failed.load(std::memory_order_relaxed),scratch,settings,consumer,pixels,
      extra_data,output_count,cancelled);
  const bool empty_udim = finalized.status == RasterFinalizeStatus::Empty &&
                          !destinations.is_empty();
  if (empty_udim) {
    std::fill_n(pixels,int64_t(pixels_num)*4,0.0f);
    for (int i=0;i<output_count-1;++i) {
      std::fill_n(extra_data[i],int64_t(pixels_num)*4,0.0f);
    }
    BKE_reportf(op->reports,RPT_WARNING,
                "UDIM %d has no covered subpixel samples; retained transparent tile",tile);
  }
  if (finalized.status != RasterFinalizeStatus::Success && !empty_udim) {
    if (abort_cancelled()) return OPERATOR_CANCELLED;
    discard_extras();
    discard_output();
    BKE_report(op->reports,RPT_ERROR,
        finalized.status == RasterFinalizeStatus::Missing ? "Color samples unavailable or non-finite; no image created" :
        finalized.status == RasterFinalizeStatus::Empty ? "No covered subpixel samples in selected tile; check UV area or increase resolution or samples" :
        finalized.status == RasterFinalizeStatus::MarginFailed ? "Polypaint margin allocation failed" :
        "Polypaint group coverage mismatch");
    return OPERATOR_CANCELLED;
  }
  const int painted = finalized.painted;
  if (abort_cancelled()) return OPERATOR_CANCELLED;
  if (!direct) {
    if (!create_output()) return OPERATOR_CANCELLED;
    std::copy_n(pixels, int64_t(pixels_num)*4, image_pixels);
    if (abort_cancelled()) return OPERATOR_CANCELLED;
  }
  if (!direct) {
    for (int i=0;i<output_count-1;++i) {
      const float *source=extra_data[i];
      if (!create_extra(i)) {
        discard_extras();
        discard_output();
        return OPERATOR_CANCELLED;
      }
      std::copy_n(source,int64_t(pixels_num)*4,extra_data[i]);
      if (abort_cancelled()) return OPERATOR_CANCELLED;
    }
  }
  if (abort_cancelled()) return OPERATOR_CANCELLED;
  for (int i=0;i<output_count-1;++i) {
    raster_release_written_image(extra_images[i],extra_ibufs[i],extra_locks[i]);
    extra_ibufs[i]=nullptr;
  }
  raster_release_written_image(image,ibuf,lock);
  ibuf=nullptr;
  if (handoff) {
    handoff->images[0]=image;
    handoff->session_uids[0]=image->id.session_uid;
    for (int i=0;i<output_count-1;++i) {
      handoff->images[i+1]=extra_images[i];
      handoff->session_uids[i+1]=extra_images[i]->id.session_uid;
    }
    handoff->count=output_count;
    rollback.committed=true;
    return OPERATOR_FINISHED;
  }
  rollback.committed=true;
  if (destinations.is_empty()) {
    Image *published[4] = {};
    for (int i=0;i<output_count-1;++i) published[i]=extra_images[i];
    published[output_count-1]=image;
    raster_publish_images(C,Span<Image *>(published,output_count),false);
    BKE_reportf(op->reports,RPT_INFO,"Created %s: %d covered pixels. Save from Image Editor",image->id.name+2,painted);
  }
  return OPERATOR_FINISHED;
}
/* Main-thread capture shared by synchronous and staged preparation. */
static bool capture_owned_color(bContext *C, wmOperator *op, const int output_count,
                                uint64_t &remaining, RasterColor &color, BakeControl *control)
{
  if (output_count<1 || output_count>4 || !color.patches.empty()) return false;
    Object *object = CTX_data_active_object(C);
    if (!object || object->type != OB_MESH) return false;
    Mesh &mesh = *id_cast<Mesh *>(object->data);
    MultiresModifierData *mmd = nullptr;
    for (ModifierData &md : object->modifiers) {
      if (md.type == eModifierType_Multires) {
        if (mmd) return false;
        mmd = reinterpret_cast<MultiresModifierData *>(&md);
      }
    }
    if (!mmd) return false;
    char resolved[4][256]={};
    int resolved_count=0;
    for (const char *property : {"attribute","attribute_2","attribute_3","attribute_4"}) {
      char name[256]={};
      RNA_string_get(op->ptr,property,name);
      if (!name[0] && resolved_count) continue;
      if (!name[0]) BLI_strncpy(name,mmd->sculpt_color_attribute,sizeof(name));
      if (!name[0] || resolved_count>=output_count) return false;
      for (int i=0;i<resolved_count;++i) {
        if (std::strcmp(resolved[i],name)==0) {
          BKE_report(op->reports,RPT_ERROR,"Duplicate Polypaint attribute");
          return false;
        }
      }
      BLI_strncpy(resolved[resolved_count++],name,sizeof(resolved[0]));
    }
    if (resolved_count!=output_count || mesh.corners_num<=0) return false;
    color.corners = mesh.corners_num;
    color.outputs = output_count;
    const uint64_t count = uint64_t(color.corners) * output_count;
    if (count > remaining / sizeof(OwnedColorPatch)) return false;
    try { color.patches.resize(size_t(count)); }
    catch (const std::exception &) { return false; }
    if (color.patches.capacity() > remaining / sizeof(OwnedColorPatch)) return false;
    remaining -= color.patches.capacity() * sizeof(OwnedColorPatch);
    for (int k=0;k<resolved_count;++k) {
      for (int ci=0;ci<color.corners;++ci) {
        if (control && control->cancelled()) return false;
        if (!bke::multires_layers::polypaint_owned_bake_patch_capture(*mmd,mesh,resolved[k],ci,remaining,
              color.patches[size_t(k)*color.corners+ci])) {
          BKE_report(op->reports,RPT_ERROR,"Owned color snapshot unavailable or exceeds budget");
          return false;
        }
      }
    }
  return true;
}

/* Validate immutable topology and tile ordering before ownership transfer. */
static bool validate_staged_geometry(const RasterGeometry &geometry, const Span<int> tiles)
{
  if (geometry.uv.empty() || geometry.offsets.size()<2 || geometry.offsets.front()!=0 ||
      geometry.offsets.back()<0 || size_t(geometry.offsets.back())!=geometry.uv.size() ||
      tiles.is_empty()) return false;
  for (size_t i=1;i<geometry.offsets.size();++i) {
    if (geometry.offsets[i]<geometry.offsets[i-1] ||
        geometry.offsets[i]-geometry.offsets[i-1]<3) return false;
  }
  for (const float2 &uv : geometry.uv) {
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
  }
  int previous=1000;
  for (const int tile : tiles) {
    if (tile<=previous || tile>2000) return false;
    previous=tile;
  }
  return true;
}

/* Main-thread only, before producer launch. Failure leaves input snapshots
 * untouched. The only potentially allocating transfer is the small tile list. */
static bool prepare_staged_job(StagedRasterJob &job, RasterGeometry &geometry,
                               RasterColor &color, const RasterSettings &settings,
                               const Span<int> tiles, const uint64_t scratch_budget)
{
  if (job.slot.load()!=StagedRasterJob::Slot::Idle || job.next_tile!=0 ||
      !job.tiles.empty() || !job.geometry.uv.empty() || !job.color.patches.empty() ||
      job.control.cancelled() || !validate_staged_geometry(geometry,tiles)) return false;
  if (settings.resolution<64 || settings.resolution>16384 ||
      settings.samples<1 || settings.samples>4 || settings.margin<0 || settings.margin>64 ||
      color.outputs<1 || color.outputs>4 || color.corners<1 ||
      size_t(color.corners)!=geometry.uv.size() ||
      color.patches.size()!=size_t(color.corners)*color.outputs) return false;
  for (const auto &patch : color.patches) if (!patch.valid) return false;
  const uint64_t estimate=uint64_t(settings.resolution)*settings.resolution*
      (64+uint64_t(color.outputs-1)*32)+(64ull<<20);
  if (estimate>scratch_budget) return false;
  /* Admit all simultaneously resident payloads, not just worker scratch.
   * Subtraction avoids overflow in cumulative accounting. */
  uint64_t remaining=geometry.admission_budget;
  const auto charge = [&](const uint64_t bytes) {
    if (bytes>remaining) return false;
    remaining-=bytes;
    return true;
  };
  if (!charge(geometry.bytes()) ||
      color.patches.capacity()>remaining/sizeof(OwnedColorPatch) ||
      !charge(uint64_t(color.patches.capacity())*sizeof(OwnedColorPatch))) return false;
  for (const auto &patch : color.patches) {
    if (patch.colors.capacity()>remaining/sizeof(float) ||
        !charge(uint64_t(patch.colors.capacity())*sizeof(float))) return false;
  }
  /* Float RGBA plus possible byte display cache; charge per-tile metadata. */
  const uint64_t image_bytes=(uint64_t(settings.resolution)*settings.resolution*20+
      (64ull<<10))*color.outputs*uint64_t(tiles.size());
  if (!charge(image_bytes) || !charge(scratch_budget) ||
      !charge(sizeof(StagedRasterJob))) return false;
  std::vector<int> tile_list;
  try { tile_list.assign(tiles.begin(),tiles.end()); }
  catch (const std::exception &) { return false; }
  if (tile_list.capacity()>remaining/sizeof(int) ||
      !charge(uint64_t(tile_list.capacity())*sizeof(int))) return false;
  job.settings=settings;
  job.settings.direct=false;
  job.scratch_budget=scratch_budget;
  job.geometry.uv.swap(geometry.uv);
  job.geometry.offsets.swap(geometry.offsets);
  job.geometry.admission_budget=geometry.admission_budget;
  job.color.patches.swap(color.patches);
  job.color.corners=color.corners;
  job.color.outputs=color.outputs;
  color.corners=0;
  color.outputs=0;
  job.tiles.swap(tile_list);
  job.control.total_tiles.store(int(job.tiles.size()));
  job.control.phase.store(BakeControl::Phase::Allocation);
  return true;
}

/* Main-thread allocation shared by synchronous and staged jobs.
 * Caller owns every created ID immediately, including on partial failure. */
static bool allocate_native_udim_images(Main *bmain, wmOperator *op, const Span<int> tiles,
                                       const int size, const int output_count,
                                       Image *(&images)[4], BakeControl *control, unsigned int *uids = nullptr)
{
  if (!bmain || tiles.is_empty() || output_count<1 || output_count>4 ||
      size<64 || size>16384) return false;
  for (Image *image : images) if (image) return false;
  int previous=1000;
  for (const int number : tiles) {
    if (number<=previous || number>2000) return false;
    previous=number;
  }
  const char *properties[] = {"attribute", "attribute_2", "attribute_3", "attribute_4"};
  int output = 0;
  for (int p = 0; p < 4; ++p) {
    if (control && control->cancelled()) return false;
    char attribute[256] = {};
    RNA_string_get(op->ptr, properties[p], attribute);
    if (p && !attribute[0]) continue;
    if (output >= output_count) return false;
    char name[128];
    std::snprintf(name, sizeof(name), "PolypaintBake.UDIM.%s", attribute[0] ? attribute : "Active");
    const float clear[4] = {0,0,0,0};
    Image *image = BKE_image_add_generated(bmain,size,size,name,32,true,
                                          IMA_GENTYPE_BLANK,clear,false,false,true);
    if (!image) return false;
    images[output] = image;
    if (uids) uids[output]=image->id.session_uid;
    ++output;
    if (image->source!=IMA_SRC_TILED) return false;
    ImageTile *first = static_cast<ImageTile *>(image->tiles.first);
    if (!first) return false;
    if (first->tile_number != tiles[0]) BKE_image_reassign_tile(image, first, tiles[0]);
    if (!BKE_image_get_tile(image,tiles[0])) return false;
    for (const int number : tiles.drop_front(1)) {
      if (control && control->cancelled()) return false;
      ImageTile *tile = BKE_image_add_tile(image, number, nullptr);
      if (!tile) return false;
      tile->gen_x = first->gen_x;
      tile->gen_y = first->gen_y;
      tile->gen_type = first->gen_type;
      tile->gen_flag = first->gen_flag;
      tile->gen_depth = first->gen_depth;
      std::copy_n(first->gen_color, 4, tile->gen_color);
      if (!BKE_image_fill_tile(image, tile) || !BKE_image_get_tile(image,number)) return false;
    }
  }
  if (output != output_count) return false;
  return true;
}

/* Requires successful prepare_staged_job and no running producer. */
static bool allocate_staged_udim_images(StagedRasterWMJob &owner, wmOperator *op)
{
  auto &job=owner.raster;
  if (job.slot.load()!=StagedRasterJob::Slot::Idle || job.tiles.empty() ||
      job.control.phase.load()!=BakeControl::Phase::Allocation) return false;
  return allocate_native_udim_images(owner.bmain,op,
      Span<int>(job.tiles.data(),job.tiles.size()),job.settings.resolution,
      job.color.outputs,owner.images,&job.control,owner.image_uids);
}

/* Job-owned native UDIM destinations. The caller supplies sorted, unique
 * occupied tiles and the resolved attribute count. No user images are reused. */
static wmOperatorStatus bake_tiles(bContext *C,
                                   wmOperator *op,
                                   const Span<int> tiles,
                                   const int output_count,
                                   BakeControl *control = nullptr,
                                   RasterGeometry *geometry = nullptr,
                                   const bool staged = false,
                                    PolypaintBakeOutputs *handoff = nullptr)
{
  if (handoff && (handoff->count || staged)) return OPERATOR_CANCELLED;
  if (tiles.is_empty() || output_count < 1 || output_count > 4) {
    return OPERATOR_CANCELLED;
  }
  if (control) {
    control->total_tiles.store(int(tiles.size()));
    control->phase.store(BakeControl::Phase::Allocation);
  }
  int previous = 1000;
  for (const int number : tiles) {
    if (number <= previous || number > 2000) return OPERATOR_CANCELLED;
    previous = number;
  }
  const RasterSettings settings = capture_raster_settings(op);
  const int size = settings.resolution;
  if (size < 64 || size > 16384) return OPERATOR_CANCELLED;
  const uint64_t permanent = (uint64_t(size)*size*20+(64ull<<10))*output_count*tiles.size();
  const uint64_t scratch = uint64_t(size) * size * (64 + uint64_t(output_count-1)*32) +
                           (64ull << 20);
  const uint64_t total_budget = geometry ? geometry->admission_budget : raster_memory_budget();
  const uint64_t geometry_bytes = geometry ? geometry->bytes() : 0;
  if (geometry_bytes > total_budget) return OPERATOR_CANCELLED;
  const uint64_t budget = total_budget - geometry_bytes;
  if (permanent > budget || scratch > budget-permanent) {
    BKE_report(op->reports, RPT_ERROR, "UDIM Polypaint images and scratch exceed memory budget");
    return OPERATOR_CANCELLED;
  }
  RasterColor color;
  const char *owned_flag = std::getenv("BLENDER_POLYPAINT_OWNED_SNAPSHOT_V01");
  const bool use_owned = staged || (owned_flag && std::strcmp(owned_flag,"1") == 0);
  if (use_owned) {
    uint64_t remaining = budget - permanent - scratch;
    if (!capture_owned_color(C,op,output_count,remaining,color,control)) return OPERATOR_CANCELLED;
  }
  if (staged) {
    auto owner=std::make_unique<StagedRasterWMJob>();
    owner->bmain=CTX_data_main(C);
    if (!geometry || !prepare_staged_job(owner->raster,*geometry,color,settings,tiles,scratch) ||
        !allocate_staged_udim_images(*owner,op) || !enqueue_staged_udim_job(C,owner.get())) {
      BKE_report(op->reports,RPT_ERROR,"Unable to prepare experimental staged Polypaint bake");
      return OPERATOR_CANCELLED;
    }
    owner.release();
    return OPERATOR_RUNNING_MODAL;
  }
  struct JobImages {
    Main *bmain;
    Image *images[4] = {};
    bool published = false;
    unsigned int uids[4] = {};
    ~JobImages()
    {
      if (!published && bmain) {
        for (int i=0;i<4;++i) {
          if (!images[i] || !uids[i]) continue;
          for (Image &live : bmain->images) {
            if (&live==images[i] && live.id.session_uid==uids[i] &&
                ID_REAL_USERS(&live.id)==1) {
              BKE_id_free(bmain,&live);
              break;
            }
          }
        }
      }
    }
  } job{CTX_data_main(C)};
  if (!allocate_native_udim_images(job.bmain,op,tiles,size,output_count,job.images,control,job.uids)) {
    return OPERATOR_CANCELLED;
  }
  RasterScratch scratch_buffers;
  if (control) control->phase.store(BakeControl::Phase::Raster);
  for (const int number : tiles) {
    if (control) control->active_tile.store(number);
    if (control && control->cancelled()) return OPERATOR_CANCELLED;
    if (bake_tile(C, op, number, Span<Image *>(job.images, output_count), control, &settings, geometry, use_owned ? &color : nullptr, &scratch_buffers) != OPERATOR_FINISHED) {
      return OPERATOR_CANCELLED;
    }
    if (scratch_buffers.retained_bytes() > scratch) {
      BKE_report(op->reports,RPT_ERROR,"UDIM retained scratch exceeds admitted budget");
      return OPERATOR_CANCELLED;
    }
    if (control) control->completed_tiles.fetch_add(1, std::memory_order_relaxed);
  }
  if (control && control->cancelled()) return OPERATOR_CANCELLED;
  if (control) control->phase.store(BakeControl::Phase::Publication);
  if (handoff) {
    for (int i=0;i<output_count;++i) {
      handoff->images[i]=job.images[i];
      handoff->session_uids[i]=job.uids[i];
    }
    handoff->count=output_count;
  }
  else {
    raster_publish_images(C,Span<Image *>(job.images,output_count),true);
  }
  job.published = true;
  return OPERATOR_FINISHED;
}

static wmOperatorStatus execute_job(bContext *C, wmOperator *op, BakeControl &control,
                                    const bool staged = false,
                                    PolypaintBakeOutputs *handoff = nullptr)
{
  if (handoff && (handoff->count || staged)) return OPERATOR_CANCELLED;
  /* Reject overlapping native bake jobs before snapshots or image allocation.
   * This also protects synchronous calls while a staged job owns the UI. */
  auto *wm=CTX_wm_manager(C);
  auto *scene=CTX_data_scene(C);
  if (active_staged_job || G.is_rendering || (wm && scene &&
      WM_jobs_test(wm,scene,WM_JOB_TYPE_OBJECT_BAKE_TEXTURE))) {
    BKE_report(op->reports,RPT_ERROR,"Another render or bake job is active");
    return OPERATOR_CANCELLED;
  }
  if (!RNA_boolean_get(op->ptr, "auto_udim")) {
    control.total_tiles.store(1);
    control.active_tile.store(RNA_int_get(op->ptr, "tile"));
    control.phase.store(BakeControl::Phase::Raster);
    const wmOperatorStatus status = bake_tile(C, op, control.active_tile.load(), {}, &control, nullptr, nullptr, nullptr, nullptr, handoff);
    if (status == OPERATOR_FINISHED) control.completed_tiles.store(1);
    return status;
  }
  Object *object = CTX_data_active_object(C);
  if (!object || object->type != OB_MESH || object->mode != OB_MODE_OBJECT) {
    return OPERATOR_CANCELLED;
  }
  const Mesh &mesh = *id_cast<Mesh *>(object->data);
  char uv_name[256] = {};
  RNA_string_get(op->ptr, "uv_map", uv_name);
  if (!resolve_uv_name(mesh, uv_name)) {
    BKE_report(op->reports, RPT_ERROR, "No valid UV map selected");
    return OPERATOR_CANCELLED;
  }
  const auto uv = mesh.attributes().lookup<float2>(uv_name, bke::AttrDomain::Corner);
  if (!uv || (*uv).size() != mesh.corners_num) {
    BKE_report(op->reports, RPT_ERROR, "UV map has invalid corner data");
    return OPERATOR_CANCELLED;
  }
  for (int i = 0; i < mesh.corners_num; ++i) {
    const float2 p = (*uv)[i];
    if (!std::isfinite(p.x) || !std::isfinite(p.y) ||
        p.x < 0 || p.x > 10 || p.y < 0 || p.y > 100) {
      BKE_report(op->reports, RPT_ERROR, "UV outside supported UDIM range");
      return OPERATOR_CANCELLED;
    }
  }
  RasterGeometry geometry;
  geometry.admission_budget = raster_memory_budget();
  const uint64_t geometry_estimate = uint64_t(mesh.corners_num)*sizeof(float2) +
      (uint64_t(mesh.faces_num)+1)*sizeof(int);
  if (geometry_estimate > geometry.admission_budget) {
    BKE_report(op->reports,RPT_ERROR,"UV geometry snapshot exceeds memory budget");
    return OPERATOR_CANCELLED;
  }
  try {
    geometry.uv.reserve(mesh.corners_num);
    geometry.offsets.reserve(size_t(mesh.faces_num)+1);
  }
  catch (const std::exception &) { return OPERATOR_CANCELLED; }
  if (geometry.bytes() > geometry.admission_budget) return OPERATOR_CANCELLED;
  for (int i = 0; i < mesh.corners_num; ++i) {
    if (control.cancelled()) return OPERATOR_CANCELLED;
    geometry.uv.push_back((*uv)[i]);
  }
  const OffsetIndices<int> mesh_faces = mesh.faces();
  for (const int fi : mesh_faces.index_range()) geometry.offsets.push_back(mesh_faces[fi].start());
  geometry.offsets.push_back(mesh.corners_num);
  const Span<float2> snapshot_uv(geometry.uv.data(), geometry.uv.size());
  const OffsetIndices<int> snapshot_faces(Span<int>(geometry.offsets.data(), geometry.offsets.size()));
  bool occupied[1000] = {};
  uint64_t degenerate_patches = 0;
  /* Clip the actual corner patch footprint, not just its vertices.
   * The raster kernel uses the same center and edge midpoints. */
  for (const int fi : snapshot_faces.index_range()) {
    const IndexRange face = snapshot_faces[fi];
    if (control.cancelled()) return OPERATOR_CANCELLED;
    if (face.size() < 3) continue;
    float2 center(0.0f);
    for (int ci : face) center += snapshot_uv[ci]/float(face.size());
    for (int local = 0; local < face.size(); ++local) {
      const int ci = face.start()+local;
      const float2 a = center;
      const float2 b = (snapshot_uv[ci]+snapshot_uv[face.start()+(local+1)%face.size()])*0.5f;
      const float2 c = (snapshot_uv[ci]+snapshot_uv[face.start()+(local+face.size()-1)%face.size()])*0.5f;
      const float2 d = snapshot_uv[ci];
      /* Reject only exactly collinear bilinear patches, not tiny valid islands.
       * A bilinear map has zero Jacobian everywhere iff these three cross
       * products vanish. Folded patches are not classified as degenerate. */
      const double ux=double(b.x)-a.x, uy=double(b.y)-a.y;
      const double vx=double(c.x)-a.x, vy=double(c.y)-a.y;
      const double wx=double(d.x)-b.x-c.x+a.x, wy=double(d.y)-b.y-c.y+a.y;
      if (ux*vy-uy*vx==0.0 && ux*wy-uy*wx==0.0 && wx*vy-wy*vx==0.0) {
        ++degenerate_patches;
        continue;
      }
      const int xmin = std::max(0,int(std::floor(std::min({a.x,b.x,c.x,d.x}))));
      const int xmax = std::min(9,int(std::ceil(std::max({a.x,b.x,c.x,d.x})))-1);
      const int ymin = std::max(0,int(std::floor(std::min({a.y,b.y,c.y,d.y}))));
      const int ymax = std::min(99,int(std::ceil(std::max({a.y,b.y,c.y,d.y})))-1);
      for (int y=ymin; y<=ymax; ++y) for (int x=xmin; x<=xmax; ++x) {
        if (control.cancelled()) return OPERATOR_CANCELLED;
        if (occupied[x+10*y]) continue;
        struct Point { double x,y; };
        Point p[16] = {{a.x,a.y},{b.x,b.y},{d.x,d.y},{c.x,c.y}};
        int n=4;
        for (int edge=0; edge<4 && n; ++edge) {
          Point q[16]; int m=0;
          const auto distance = [&](Point v) {
            switch(edge) {
              case 0: return v.x-x;
              case 1: return x+1-v.x;
              case 2: return v.y-y;
              default: return y+1-v.y;
            }
          };
          for (int i=0;i<n;++i) {
            const Point u=p[i],v=p[(i+1)%n];
            const double du=distance(u),dv=distance(v);
            if (du>=0) q[m++]=u;
            if ((du>=0)!=(dv>=0)) {
              const double t=du/(du-dv);
              q[m++]={u.x+t*(v.x-u.x),u.y+t*(v.y-u.y)};
            }
          }
          n=m; std::copy_n(q,n,p);
        }
        double area=0;
        for (int i=1;i+1<n;++i) {
          area+=(p[i].x-p[0].x)*(p[i+1].y-p[0].y)-
                (p[i].y-p[0].y)*(p[i+1].x-p[0].x);
        }
        if (area!=0) occupied[x+10*y]=true;
      }
    }
  }
  if (degenerate_patches) {
    BKE_reportf(op->reports,RPT_WARNING,"Skipped %llu zero-area UV corner patches",
                static_cast<unsigned long long>(degenerate_patches));
  }
  std::vector<int> tiles;
  for (int i=0;i<1000;++i) if (occupied[i]) tiles.push_back(1001+i);
  if (tiles.empty()) {
    BKE_report(op->reports,RPT_ERROR,"No occupied Polypaint UDIM tiles");
    return OPERATOR_CANCELLED;
  }
  int output_count=1;
  for (const char *property : {"attribute_2","attribute_3","attribute_4"}) {
    char name[256]={};
    RNA_string_get(op->ptr,property,name);
    if (name[0]) ++output_count;
  }
  return bake_tiles(C,op,Span<int>(tiles.data(),tiles.size()),output_count,&control,&geometry,staged,handoff);
}

/* The synchronous adapter owns control for the entire invocation. A future
 * WM job must own this state independently of the operator lifetime. */
static wmOperatorStatus exec(bContext *C, wmOperator *op)
{
  BakeControl control;
  wmOperatorStatus status = OPERATOR_CANCELLED;
  const bool staged=RNA_boolean_get(op->ptr,"experimental_async") &&
                    RNA_boolean_get(op->ptr,"auto_udim");
  try { status = execute_job(C, op, control, staged); }
  catch (const std::exception &) {
    BKE_report(op->reports,RPT_ERROR,"Polypaint bake failed during allocation or processing");
  }
  if (status==OPERATOR_RUNNING_MODAL) {
    /* Store identity in operator RNA, not a borrowed job pointer. */
    RNA_int_set(op->ptr,"staged_job_token",int(staged_job_identity & 0x7fffffff));
    RNA_int_set(op->ptr,"staged_job_epoch",int((staged_job_identity >> 31) & 0x7fffffff));
    WM_event_add_modal_handler(C,op);
    return status;
  }
  control.active_tile.store(0);
  control.phase.store(status == OPERATOR_FINISHED ? BakeControl::Phase::Finished :
                      control.cancelled() ? BakeControl::Phase::Cancelled : BakeControl::Phase::Failed);
  return status;
}
static wmOperatorStatus modal(bContext * /*C*/, wmOperator *op, const wmEvent *event)
{
  const uint64_t token=uint64_t(RNA_int_get(op->ptr,"staged_job_token")) |
      (uint64_t(RNA_int_get(op->ptr,"staged_job_epoch")) << 31);
  if (!active_staged_job || active_staged_job->identity!=token) {
    const bool success=staged_terminal_identity!=0 &&
        staged_terminal_identity==token && staged_terminal_success;
    if (staged_terminal_identity!=0 && staged_terminal_identity==token) {
      if (success) {
        BKE_reportf(op->reports,RPT_INFO,"Polypaint UDIM completed: %d tiles",staged_terminal_completed);
      }
      else {
        const char *reason="Cancelled";
        switch (staged_terminal_failure) {
          case StagedRasterJob::Failure::Raster: reason="Raster failed"; break;
          case StagedRasterJob::Failure::Copy: reason="Image copy failed"; break;
          case StagedRasterJob::Failure::Publication: reason="Publication failed"; break;
          case StagedRasterJob::Failure::Exception: reason="Processing exception"; break;
          case StagedRasterJob::Failure::None: break;
        }
        BKE_reportf(op->reports,RPT_WARNING,"Polypaint UDIM: %s (%d/%d tiles)",reason,staged_terminal_completed,staged_terminal_total);
      }
    }
    return success ? OPERATOR_FINISHED|OPERATOR_PASS_THROUGH :
                     OPERATOR_CANCELLED|OPERATOR_PASS_THROUGH;
  }
  if (event->type==EVT_ESCKEY && event->val==KM_PRESS) {
    active_staged_job->raster.request_stop();
    return OPERATOR_RUNNING_MODAL;
  }
  return OPERATOR_PASS_THROUGH;
}
} // namespace blender::ed::sculpt_paint::polypaint_uv_v01

static wmOperatorStatus polypaint_uv_bake_v01_invoke(bContext *C, wmOperator *op, const wmEvent *)
{
  if (!RNA_struct_property_is_set(op->ptr, "auto_udim")) {
    RNA_boolean_set(op->ptr, "auto_udim", true);
  }
  return WM_operator_props_dialog_popup(C, op, 420);
}

static void SCULPT_OT_multires_polypaint_uv_bake_v01(wmOperatorType *ot)
{
  ot->name="Bake Multires Polypaint to UV";
  ot->idname="SCULPT_OT_multires_polypaint_uv_bake_v01";
  ot->description="Bake high-resolution Polypaint to an image or occupied UDIM tiles";
  ot->exec=polypaint_uv_v01::exec;
  ot->modal=polypaint_uv_v01::modal;
  ot->invoke=polypaint_uv_bake_v01_invoke;
  ot->flag=OPTYPE_REGISTER|OPTYPE_UNDO;
  RNA_def_string(ot->srna,"attribute",nullptr,256,"Color Attribute","Empty uses the active Multires Polypaint attribute");
  RNA_def_string(ot->srna,"attribute_2",nullptr,256,"Color Attribute 2","Optional second output");
  RNA_def_string(ot->srna,"attribute_3",nullptr,256,"Color Attribute 3","Optional third output");
  RNA_def_string(ot->srna,"attribute_4",nullptr,256,"Color Attribute 4","Optional fourth output");
  RNA_def_string(ot->srna,"uv_map",nullptr,256,"UV Map","Empty uses active or sole UV map; V01 uses bilinear cage UV patches");
  RNA_def_int(ot->srna,"resolution",2048,64,16384,"Resolution","Square image size (subject to memory admission)",64,16384);
  RNA_def_boolean(ot->srna,"auto_udim",false,"Automatic UDIM","Bake occupied UV tiles into native tiled images");
  RNA_def_boolean(ot->srna,"experimental_async",false,"Experimental Async UDIM","Use staged background rasterization for automatic UDIM only");
  RNA_def_property_flag(RNA_def_int(ot->srna,"staged_job_token",0,0,2147483647,"Job Token","Internal job identity",0,2147483647),PROP_HIDDEN|PROP_SKIP_SAVE);
  RNA_def_property_flag(RNA_def_int(ot->srna,"staged_job_epoch",0,0,2147483647,"Job Epoch","Internal job identity high bits",0,2147483647),PROP_HIDDEN|PROP_SKIP_SAVE);
  RNA_def_int(ot->srna,"tile",1001,1001,2000,"UDIM Tile","One separate image per invocation",1001,1100);
  RNA_def_int(ot->srna,"samples",2,1,4,"Samples per Axis","1 to 4 samples per axis",1,4);
  RNA_def_int(ot->srna,"margin",8,0,64,"Margin","Pixel dilation within this tile",0,32);
}

} // namespace blender::ed::sculpt_paint
