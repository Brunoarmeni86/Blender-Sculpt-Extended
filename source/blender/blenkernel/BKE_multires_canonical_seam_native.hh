/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <vector>
#include "BKE_multires_canonical_seam_perf06.hh"
#include "BKE_subdiv_ccg.hh"
#include "BLI_offset_indices.hh"

namespace blender {

/* Independent native topology enumeration; diagnostic only. */
template<typename Add>
inline bool multires_perf06_enumerate_seam_stage(const SubdivCCG &ccg,
                                                const OffsetIndices<int> faces,
                                                const int stage,
                                                const Add &add)
{
  using namespace bke::multires_canonical_seam;
  const int side=ccg.grid_size, area=ccg.grid_area;
  if (stage<0 || stage>=6 || side<2 || area!=int64_t(side)*side ||
      ccg.positions.size()!=int64_t(ccg.grids_num)*area) return false;
  const auto slot = [&](int grid,int x,int y) -> Slot {
    if (grid<0 || grid>=ccg.grids_num || x<0 || x>=side || y<0 || y>=side)
      return uint64_t(ccg.positions.size());
    return uint64_t(grid)*area+uint64_t(y)*side+x;
  };
  const auto inner = [&](const auto &add) {
    for (const int face_i : faces.index_range()) {
      const IndexRange face = faces[face_i];
      if (face.is_empty() || face.size() > 64) {
        return false;
      }
      int prev = int(face.last());
      std::vector<Slot> center;
      for (int grid : face) {
        for (int i = 1; i < side; ++i) {
          if (!add(Kind::Pair, {slot(prev, i, 0), slot(grid, 0, i)})) {
            return false;
          }
        }
        center.push_back(slot(grid, 0, 0));
        prev = grid;
      }
      if (!add(Kind::Accumulate, center)) {
        return false;
      }
    }
    return true;
  };
  const auto edges = [&](const auto &add) {
    for (const auto &edge : ccg.adjacent_edges) {
      const auto &rows = edge.boundary_coords;
      if (rows.size() <= 1) {
        continue;
      }
      if (rows.size() > 64) {
        return false;
      }
      for (const auto &row : rows) {
        if (row.size() != int64_t(side) * 2) {
          return false;
        }
      }
      for (int i = 1; i < side * 2 - 1; ++i) {
        std::vector<Slot> group;
        for (const auto &row : rows) {
          const auto &c = row[i];
          group.push_back(slot(c.grid_index, c.x, c.y));
        }
        if (!add(Kind::Accumulate, group)) {
          return false;
        }
      }
    }
    return true;
  };
  const auto verts = [&](const auto &add) {
    for (const auto &vert : ccg.adjacent_verts) {
      const auto &coords = vert.corner_coords;
      if (coords.size() <= 1) {
        continue;
      }
      if (coords.size() > 64) {
        return false;
      }
      std::vector<Slot> group;
      for (const auto &c : coords) {
        group.push_back(slot(c.grid_index, c.x, c.y));
      }
      if (!add(Kind::Accumulate, group)) {
        return false;
      }
    }
    return true;
  };
  return stage<=1 ? inner(add) :
         (stage==2 || stage==4) ? edges(add) : verts(add);
}

}  // namespace blender
