/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_sculpt_facesets_quad_domain_v18.hh"
#include <array>
#include <cstddef>
#include <vector>

namespace blender::bke::facesets_quad_v18 {

/* Four edge neighbors per cell. Point contact alone is not adjacency.
 * Equal-resolution reference: seam orientation comes from topology, never
 * spatial proximity. Open boundaries have no neighbor. Nonmanifold edges
 * must be rejected or handled explicitly by the future native adapter. */
enum class QuadEdge { XMin, XMax, YMin, YMax };
struct QuadAddress {
  int grid = -1, x = 0, y = 0;
  bool operator==(const QuadAddress &b) const
  {
    return grid == b.grid && x == b.x && y == b.y;
  }
};
struct SeamLink {
  int grid = -1;
  QuadEdge edge = QuadEdge::XMin;
  bool reverse = false;
};

class QuadAdjacency {
  int cells_ = 0;
  std::vector<std::array<SeamLink, 4>> links_;

  static bool valid_edge(QuadEdge e)
  {
    return int(e) >= 0 && int(e) < 4;
  }
  bool valid_grid(int grid) const
  {
    return grid >= 0 && size_t(grid) < links_.size();
  }
  QuadAddress boundary_cell(int grid, QuadEdge edge, int t) const
  {
    switch (edge) {
      case QuadEdge::XMin: return {grid, 0, t};
      case QuadEdge::XMax: return {grid, cells_ - 1, t};
      case QuadEdge::YMin: return {grid, t, 0};
      case QuadEdge::YMax: return {grid, t, cells_ - 1};
    }
    return {};
  }

 public:
  QuadAdjacency(int grid_count, int side)
  {
    if (grid_count > 0 && supported_side(side)) {
      cells_ = side - 1;
      links_.resize(size_t(grid_count));
    }
  }
  bool valid(QuadAddress q) const
  {
    return valid_grid(q.grid) && q.x >= 0 && q.y >= 0 &&
           q.x < cells_ && q.y < cells_;
  }

  /* Register a reciprocal half-edge pair atomically. Duplicate identical
   * declarations are harmless; conflicting/nonmanifold joins are refused
   * without changing the existing mapping. The caller must reject entire
   * nonmanifold coarse edges before registration, not choose a first pair. */
  bool connect(int a, QuadEdge ea, int b, QuadEdge eb, bool reverse)
  {
    if (!valid_grid(a) || !valid_grid(b) || a == b ||
        !valid_edge(ea) || !valid_edge(eb)) {
      return false;
    }
    SeamLink &la = links_[a][int(ea)];
    SeamLink &lb = links_[b][int(eb)];
    if (la.grid >= 0 || lb.grid >= 0) {
      return la.grid == b && la.edge == eb && la.reverse == reverse &&
             lb.grid == a && lb.edge == ea && lb.reverse == reverse;
    }
    la = {b, eb, reverse};
    lb = {a, ea, reverse};
    return true;
  }

  QuadAddress neighbor(QuadAddress q, QuadEdge edge) const
  {
    if (!valid(q) || !valid_edge(edge)) { return {}; }
    switch (edge) {
      case QuadEdge::XMin: if (q.x > 0) { --q.x; return q; } break;
      case QuadEdge::XMax: if (q.x + 1 < cells_) { ++q.x; return q; } break;
      case QuadEdge::YMin: if (q.y > 0) { --q.y; return q; } break;
      case QuadEdge::YMax: if (q.y + 1 < cells_) { ++q.y; return q; } break;
    }
    const SeamLink &link = links_[q.grid][int(edge)];
    if (link.grid < 0) { return {}; }
    int t = (edge == QuadEdge::XMin || edge == QuadEdge::XMax) ? q.y : q.x;
    if (link.reverse) { t = cells_ - 1 - t; }
    return boundary_cell(link.grid, link.edge, t);
  }
};

/* Within a base polygon, Blender CCG stitches previous grid (i,0)
 * to current grid (0,i). The cell-level mapping is therefore YMin of
 * previous -> XMin of current, with no parameter reversal.
 * Build into an unpublished graph; discard graph on any failure. */
inline bool connect_base_face(QuadAdjacency &graph, int first, int count)
{
  if (first < 0 || count < 3 || count > 2147483647 - first) { return false; }
  for (int i = 0; i < count; ++i) {
    const int next = i + 1 == count ? 0 : i + 1;
    if (!graph.connect(first + i, QuadEdge::YMin,
                       first + next, QuadEdge::XMin, false)) {
      return false;
    }
  }
  return true;
}

}  // namespace blender::bke::facesets_quad_v18
