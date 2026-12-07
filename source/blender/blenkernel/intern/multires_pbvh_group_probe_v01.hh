/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>

namespace blender::bke::pbvh::group_probe_v01 {

inline int factor(const char *value)
{
  if (value && value[0] && value[1] == '\0' &&
      (value[0] == '2' || value[0] == '4'))
  {
    return value[0] - '0';
  }
  return 1;
}

inline int leaf_faces(const int area, const char *value)
{
  /* Diagnostic only: change the PBVH partition size, never the CCG sample count.
   * Apply the factor AFTER the native minimum so high levels can also be tested. */
  return area > 0 ? std::max(800 / area, 1) * factor(value) : 1;
}
/* C5b: conservative expanded layout and logical staging target.
 * Zero means invalid input. A single whole coarse face may exceed the
 * target and remains indivisible; this is not a GPU memory guarantee. */
inline constexpr int grid_budget(const int side)
{
  if (side < 2 || int64_t(side) * side > std::numeric_limits<int>::max()) {
    return 0;
  }
  constexpr int64_t bytes = 32LL * 1024 * 1024;
  const int64_t cells = int64_t(side - 1) * (side - 1);
  const int64_t vertices = 4 * cells;
  const int64_t by_payload = bytes / 32 / vertices;
  const int64_t by_offset = std::numeric_limits<int>::max() / vertices;
  const int64_t by_tri = std::numeric_limits<uint32_t>::max() / 6 / cells;
  const int64_t by_line = std::numeric_limits<uint32_t>::max() / 4 / side / (side - 1);
  return int(std::max<int64_t>(1, std::min({by_payload, by_offset, by_tri, by_line})));
}
inline constexpr int nonempty_split(const int size, const int proposed)
{
  return size <= 1 ? 0 : (proposed > 0 && proposed < size ? proposed : size / 2);
}
}  // namespace blender::bke::pbvh::group_probe_v01
