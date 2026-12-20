/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstdint>

namespace blender::bke::multires_corrections::hybrid {
/* Map a source grid sample to the coincident parametric target sample.
 * This is not a displacement transfer: new samples, frame changes and
 * stitched reader dependencies still require native reconstruction.
 * Caller must independently establish persistent corner identity. */
inline bool coincident_subdivide_sample(const int source_level,
                                        const int target_level,
                                        const int source_sample,
                                        int &target_sample)
{
  if (source_level < 1 || target_level <= source_level || target_level > 13 ||
      source_sample < 0) {
    return false;
  }
  const int64_t source_side = (int64_t(1) << (source_level - 1)) + 1;
  const int64_t target_side = (int64_t(1) << (target_level - 1)) + 1;
  if (int64_t(source_sample) >= source_side * source_side) {
    return false;
  }
  const int64_t stride = int64_t(1) << (target_level - source_level);
  const int64_t x = (source_sample % source_side) * stride;
  const int64_t y = (source_sample / source_side) * stride;
  target_sample = int(y * target_side + x);
  return true;
}
}  // namespace blender::bke::multires_corrections::hybrid
