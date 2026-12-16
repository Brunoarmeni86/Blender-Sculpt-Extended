/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <array>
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
/* Compare raw native reader footprints at a coincident lattice point.
 * Only for unchanged physical corner ordering, established by the caller.
 * A new target-only sample has no source reader witness; it must be
 * enumerated separately. Neither this mapping nor a matching footprint
 * certifies the numerical response of a writer. */
inline bool coincident_reader_slots_match(const int source_level,
                                          const int target_level,
                                          const int corners,
                                          const std::array<uint64_t, 4> &source,
                                          const int source_count,
                                          const std::array<uint64_t, 4> &target,
                                          const int target_count)
{
  if (source_level < 1 || target_level <= source_level || target_level > 13 ||
      corners <= 0 || source_count < 0 || source_count > 4 ||
      target_count != source_count) {
    return false;
  }
  const uint64_t source_side = (uint64_t(1) << (source_level - 1)) + 1;
  const uint64_t target_side = (uint64_t(1) << (target_level - 1)) + 1;
  const uint64_t source_area = source_side * source_side;
  const uint64_t target_area = target_side * target_side;
  std::array<uint64_t, 4> mapped{}, actual = target;
  for (int j = 0; j < source_count; ++j) {
    const uint64_t corner = source[j] / source_area;
    int sample = -1;
    if (corner >= uint64_t(corners) ||
        target[j] >= uint64_t(corners) * target_area ||
        !coincident_subdivide_sample(source_level, target_level,
                                     int(source[j] % source_area), sample))
    {
      return false;
    }
    mapped[j] = corner * target_area + uint64_t(sample);
  }
  std::sort(mapped.begin(), mapped.begin() + source_count);
  std::sort(actual.begin(), actual.begin() + target_count);
  return std::adjacent_find(mapped.begin(), mapped.begin() + source_count) ==
             mapped.begin() + source_count &&
         std::equal(mapped.begin(), mapped.begin() + source_count, actual.begin());
}
}  // namespace blender::bke::multires_corrections::hybrid
