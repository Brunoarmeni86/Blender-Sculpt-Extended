/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

namespace blender::multires_subdivide_grid_order_v06 {

/* CSR partition of reshape faces by original grid. Stable ascending face
 * order within each grid matches the single-thread face traversal. Distinct
 * grids have distinct output storage. No coordinates or evaluator data are
 * retained here. The owner is the existing transaction-local topology cache. */
struct GridOrder {
  std::vector<int> offsets;
  std::vector<int> faces;

  bool ready() const
  {
    return !offsets.empty();
  }

  /* Returns false on invalid topology without changing this object. Allocation
   * failure propagates through the existing detached subdivision recovery. */
  bool build(const int *face_grids, const std::size_t count, const int grids)
  {
    if (grids < 0 || count > std::size_t(std::numeric_limits<int>::max()) ||
        (count != 0 && !face_grids)) {
      return false;
    }
    GridOrder candidate;
    candidate.offsets.resize(std::size_t(grids) + 1, 0);
    for (std::size_t f = 0; f < count; ++f) {
      const int g = face_grids[f];
      if (g < 0 || g >= grids) {
        return false;
      }
      ++candidate.offsets[std::size_t(g) + 1];
    }
    for (std::size_t g = 1; g < candidate.offsets.size(); ++g) {
      candidate.offsets[g] += candidate.offsets[g - 1];
    }
    candidate.faces.resize(count);
    std::vector<int> next(candidate.offsets.begin(), candidate.offsets.end() - 1);
    for (std::size_t f = 0; f < count; ++f) {
      candidate.faces[next[face_grids[f]]++] = int(f);
    }
    offsets.swap(candidate.offsets);
    faces.swap(candidate.faces);
    return true;
  }
};

}  // namespace blender::multires_subdivide_grid_order_v06
