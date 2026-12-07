/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace blender::bke::subdiv_ccg_t11 {

inline constexpr int max_regional_tune_entries = 64;

/* Only schedule independent coarse-face work. The native evaluator,
 * precision, displacement, mask and post-evaluation normals are unchanged.
 * The legacy grain remains the fallback for small grids and single-thread
 * execution. The target is a heuristic, not a memory cap or speed guarantee. */
inline constexpr int scalar_face_grain(const int faces,
                                        const int grids,
                                        const int grid_area,
                                        const int threads)
{
  constexpr int legacy = 1024;
  constexpr int64_t target_samples = 131072;
  if (faces <= 1 || grids < faces || grid_area < 1024 || threads <= 1) {
    return legacy;
  }
  const int64_t samples = int64_t(grids) * grid_area;
  const int64_t samples_per_face = (samples + faces - 1) / faces;
  const int64_t work_grain = std::max<int64_t>(1, target_samples / samples_per_face);
  const int64_t parallel_grain = std::max<int64_t>(1, int64_t(faces) / (4LL * threads));
  return int(std::min<int64_t>(legacy, std::min(work_grain, parallel_grain)));
}

/* The existing regional batch scheduler uses whole faces. Report the
 * largest number of maximum-sized faces that fits its logical scratch
 * budget, or zero when even one face cannot fit. Divide before multiplying
 * so malformed/large inputs cannot wrap a byte product. Not a process cap. */
inline constexpr int regional_batch_scratch_fit(const int corners,
                                               const int area,
                                               const int64_t bytes_per_point,
                                               const int workers)
{
  if (corners <= 0 || area <= 0 || bytes_per_point <= 0 || workers <= 0) {
    return 0;
  }
  constexpr int64_t worker_limit = 1024 * 1024;
  constexpr int64_t total_limit = 32 * 1024 * 1024;
  const int64_t budget = std::min(worker_limit, total_limit / workers);
  const int64_t fits = budget / bytes_per_point / area / corners;
  return int(std::min<int64_t>(32, fits));
}

/* The diagnostic override accepts unsigned decimal text only. Saturate
 * safely at the existing maximum; reject trailing garbage and avoid atoi
 * overflow. Zero means automatic scheduling. */
inline constexpr int forced_face_batch(const char *text)
{
  int value = 0;
  if (!text) {
    return 0;
  }
  for (; *text; ++text) {
    if (*text < '0' || *text > '9') {
      return 0;
    }
    value = std::min(32, value * 10 + (*text - '0'));
  }
  return value;
}

/* C3: map coincident interior samples between dyadic grids without rounding.
 * No boundary reuse, interpolation or proof of cache identity. Caller
 * validates the immutable cage, topology, assets and complete cache. */
inline constexpr int64_t coincident_limit_index(const int element,
                                                const int side,
                                                const int area,
                                                const int cache_side,
                                                const int cached_grids)
{
  if (element < 0 || side < 3 || area <= 0 ||
      int64_t(side) * side != area || cache_side < 3 || cache_side > 33 ||
      cached_grids <= 0) {
    return -1;
  }
  const int grid = element / area;
  if (grid >= cached_grids) return -1;
  const int local = element % area;
  const int x = local % side, y = local / side;
  const int width = side - 1, cached_width = cache_side - 1;
  if (x == 0 || y == 0 || x == width || y == width) return -1;
  const int64_t sx = int64_t(x) * cached_width, sy = int64_t(y) * cached_width;
  if (sx % width || sy % width) return -1;
  const int64_t ix = sx / width - 1, iy = sy / width - 1;
  const int inner = cache_side - 2;
  if (ix < 0 || iy < 0 || ix >= inner || iy >= inner) return -1;
  return int64_t(grid) * inner * inner + iy * inner + ix;
}

/* Compact, ordered sample ranges for the existing S04 tiled evaluator.
 * Keep gaps untouched; adjacent ranges merge. All coordinates fit the
 * existing signed CCG sample domain, checked by the caller. */
struct TileSpan {
  int64_t start = 0, count = 0, end_chunk = 0;
};

inline bool append_tile_span(std::vector<TileSpan> &spans,
                             const int64_t start,
                             const int64_t count,
                             const int64_t extent,
                             const int tile_points)
{
  if (start < 0 || count <= 0 || extent <= 0 || start >= extent ||
      count > extent - start || tile_points <= 0) {
    return false;
  }
  if (!spans.empty()) {
    TileSpan &last = spans.back();
    const int64_t end = last.start + last.count;
    if (start < end) {
      return false;
    }
    if (start == end) {
      const int64_t previous = spans.size() == 1 ? 0 : spans[spans.size() - 2].end_chunk;
      last.count += count;
      last.end_chunk = previous + 1 + (last.count - 1) / tile_points;
      return true;
    }
  }
  const int64_t previous = spans.empty() ? 0 : spans.back().end_chunk;
  spans.push_back({start, count, previous + 1 + (count - 1) / tile_points});
  return true;
}

inline bool tile_span_at(const std::vector<TileSpan> &spans,
                         const int64_t chunk,
                         const int tile_points,
                         int64_t &start,
                         int &count)
{
  if (chunk < 0 || tile_points <= 0 || spans.empty() || chunk >= spans.back().end_chunk) {
    return false;
  }
  const auto it = std::upper_bound(
      spans.begin(), spans.end(), chunk,
      [](int64_t index, const TileSpan &span) { return index < span.end_chunk; });
  const int64_t previous = it == spans.begin() ? 0 : (it - 1)->end_chunk;
  const int64_t offset = (chunk - previous) * tile_points;
  start = it->start + offset;
  count = int(std::min<int64_t>(tile_points, it->count - offset));
  return count > 0;
}

static_assert(scalar_face_grain(1536,6144,4225,16)==7);
static_assert(scalar_face_grain(1536,6144,4225,1)==1024);
static_assert(scalar_face_grain(1536,6144,81,16)==1024);
static_assert(scalar_face_grain(8,32,4225,32)==1);

}  // namespace blender::bke::subdiv_ccg_t11
