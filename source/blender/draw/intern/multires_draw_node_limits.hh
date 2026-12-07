/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstdint>
#include <limits>

namespace blender::draw::pbvh::node_limits {
/* Conservative full-display node counts. The existing signed CCG domain
 * bounds the arithmetic, but does not bound the expanded flat VBO or IBO.
 * Visibility may lower triangle counts, not full-layout vertex offsets.
 * This is a risk census, not a GPU allocation or draw admission policy. */
struct Counts {
  bool valid = false;
  uint64_t vertices = 0, triangle_indices = 0, line_indices = 0;
  constexpr bool representable() const
  {
    return valid && vertices <= uint64_t(std::numeric_limits<int>::max()) &&
           triangle_indices <= uint64_t(std::numeric_limits<uint32_t>::max()) &&
           line_indices <= uint64_t(std::numeric_limits<uint32_t>::max());
  }
};
inline constexpr Counts full_display(const int64_t grids, const int64_t side, const bool flat)
{
  constexpr int64_t limit = std::numeric_limits<int>::max();
  if (grids < 0 || side < 2 || side > limit / side) return {};
  const int64_t area = side * side;
  if (grids > limit / area) return {};
  const uint64_t quads = uint64_t(grids) * uint64_t(side-1) * uint64_t(side-1);
  return {true, flat ? 4 * quads : uint64_t(grids) * uint64_t(area),
          6 * quads, uint64_t(grids) * 4 * uint64_t(side) * uint64_t(side-1)};
}
}  // namespace blender::draw::pbvh::node_limits
