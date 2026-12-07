/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <limits>

namespace blender::bke::subdiv_ccg_s300 {

/* The current CCG has signed int sample indices and short grid coordinates.
 * This is a representability gate, not a memory budget or a draw limit.
 * A valid resolution is 2^level + 1 and a corner grid has side 2^(level-1)+1. */
struct Layout {
  bool valid = false;
  int side = 0;
  int area = 0;
  int64_t samples = 0;
};

inline constexpr Layout checked_layout(const int resolution, const int64_t corners)
{
  if (resolution < 3 || corners < 0 ||
      corners > std::numeric_limits<int>::max()) {
    return {};
  }
  const int64_t intervals = int64_t(resolution) - 1;
  if ((intervals & (intervals - 1)) != 0 ||
      intervals / 2 > std::numeric_limits<short>::max()) {
    return {};
  }
  const int64_t side = intervals / 2 + 1;
  const int64_t area = side * side;
  const int64_t index_max = std::numeric_limits<int>::max();
  if (area > index_max || corners > index_max / area) {
    return {};
  }
  return {true, int(side), int(area), corners * area};
}

/* Reporting counts are not allocation sizes. The accepted signed sample
 * domain can still describe more than INT_MAX edges or face corners. */
struct TopologyCounts {
  int64_t vertices = 0;
  int64_t edges = 0;
  int64_t faces = 0;
  int64_t loops = 0;
};

inline constexpr TopologyCounts topology_counts(const int grids, const int side)
{
  const int64_t resolution = int64_t(side) * 2 - 1;
  if (resolution < 3 || resolution > std::numeric_limits<int>::max()) {
    return {};
  }
  const Layout layout = checked_layout(int(resolution), grids);
  if (!layout.valid || layout.side != side) {
    return {};
  }
  const int64_t cells = int64_t(side) - 1;
  const int64_t faces = int64_t(grids) * cells * cells;
  return {layout.samples, int64_t(grids) * 2 * side * cells, faces, faces * 4};
}

}  // namespace blender::bke::subdiv_ccg_s300
