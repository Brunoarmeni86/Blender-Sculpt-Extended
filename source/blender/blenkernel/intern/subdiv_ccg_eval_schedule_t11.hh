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

static_assert(scalar_face_grain(1536,6144,4225,16)==7);
static_assert(scalar_face_grain(1536,6144,4225,1)==1024);
static_assert(scalar_face_grain(1536,6144,81,16)==1024);
static_assert(scalar_face_grain(8,32,4225,32)==1);

}  // namespace blender::bke::subdiv_ccg_t11
