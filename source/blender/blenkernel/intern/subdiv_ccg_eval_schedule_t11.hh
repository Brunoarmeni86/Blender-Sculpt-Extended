/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstdint>

namespace blender::bke::subdiv_ccg_t11 {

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

static_assert(scalar_face_grain(1536,6144,4225,16)==7);
static_assert(scalar_face_grain(1536,6144,4225,1)==1024);
static_assert(scalar_face_grain(1536,6144,81,16)==1024);
static_assert(scalar_face_grain(8,32,4225,32)==1);

}  // namespace blender::bke::subdiv_ccg_t11
