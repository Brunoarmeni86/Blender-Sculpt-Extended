/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace blender::ed::sculpt_paint::undo {

/* Grid has the native uniform_id, level, totid and owning ids fields.
 * Allocation policy lets reference CI exercise the exact ownership code. */
template<typename Grid, typename Allocation> struct FaceSetGridSnapshotV17 {
  std::vector<Grid> grids;
  FaceSetGridSnapshotV17() = default;
  FaceSetGridSnapshotV17(const FaceSetGridSnapshotV17 &) = delete;
  FaceSetGridSnapshotV17 &operator=(const FaceSetGridSnapshotV17 &) = delete;
  ~FaceSetGridSnapshotV17()
  {
    for (auto &grid : grids) {
      if (grid.ids) { Allocation::free(grid.ids); }
    }
  }
  void capture(const size_t index, const Grid &source)
  {
    auto &saved = grids[index];
    /* Each slot is captured once, after layout validation. */
    saved = source;
    saved.ids = nullptr;
    if (source.ids) {
      saved.ids = Allocation::allocate(source.totid);
      std::copy_n(source.ids, source.totid, saved.ids);
    }
  }
  void exchange(const size_t index, Grid &live)
  {
    std::swap(grids[index], live);
  }
  size_t memory_bytes() const
  {
    size_t bytes = sizeof(*this) + grids.capacity() * sizeof(Grid);
    for (const auto &grid : grids) {
      if (grid.ids) { bytes += size_t(grid.totid) * sizeof(int); }
    }
    return bytes;
  }
};

}  // namespace blender::ed::sculpt_paint::undo
