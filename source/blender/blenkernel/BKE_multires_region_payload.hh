/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <vector>

/* T15.3I-A preparation only. A payload is not permission to write.
 * No writable pointer into live MDisps is retained. The copy primitive is
 * exercised exclusively on independently allocated scratch in this phase. */
namespace blender::bke::multires_journal {

using GridTriple = float[3];

struct GridPayloadView {
  const GridTriple *data = nullptr;
  int level = 0, area = 0;
};

class PreparedRegionPayload {
  std::unique_ptr<GridTriple[]> values_;
  std::vector<int> grids_;
  int area_ = 0;
  const char *reason_ = "unprepared";

 public:
  static constexpr uint64_t budget = uint64_t(64) * 1024 * 1024;
  bool valid() const { return bool(values_); }
  const char *reason() const { return reason_; }
  const std::vector<int> &grids() const { return grids_; }
  uint64_t samples() const { return uint64_t(grids_.size()) * area_; }

  template<typename ReadDescriptor, typename ReadValue>
  bool prepare(int grids_num, int level, int area,
               const int *selected, uint64_t selected_count, uint64_t staged_count,
               const ReadDescriptor &descriptor, const ReadValue &value)
  {
    values_.reset();
    grids_.clear();
    area_ = 0;
    reason_ = "layout";
    if (grids_num <= 0 || grids_num > 262144 || level < 1 || level > 13 || area <= 0 ||
        !selected || selected_count == 0 || selected_count > uint64_t(grids_num) ||
        staged_count != selected_count * uint64_t(area)) {
      return false;
    }
    const uint64_t grid_bytes = uint64_t(area) * sizeof(GridTriple);
    if (staged_count > budget / sizeof(GridTriple)) {
      reason_ = "payload_budget";
      return false;
    }
    /* Reject overlapping selected OR excluded displacement storage. This
     * proves only disjoint address ranges, not allocation ownership. */
    struct Range { uintptr_t start, end; };
    std::vector<Range> ranges;
    ranges.reserve(grids_num);
    for (int g = 0; g < grids_num; ++g) {
      const GridPayloadView d = descriptor(g);
      const uintptr_t start = reinterpret_cast<uintptr_t>(d.data);
      if (!d.data || d.level != level || d.area != area ||
          start % alignof(float) || grid_bytes > std::numeric_limits<uintptr_t>::max() - start) {
        reason_ = "descriptor";
        return false;
      }
      ranges.push_back({start, start + uintptr_t(grid_bytes)});
    }
    std::sort(ranges.begin(), ranges.end(), [](const Range &a, const Range &b) {
      return a.start < b.start;
    });
    for (int i = 1; i < grids_num; ++i) {
      if (ranges[i - 1].end > ranges[i].start) {
        reason_ = "aliased_payload";
        return false;
      }
    }
    std::vector<uint8_t> seen(grids_num, 0);
    for (uint64_t i = 0; i < selected_count; ++i) {
      const int g = selected[i];
      if (g < 0 || g >= grids_num || seen[g]) {
        reason_ = "selected_grid";
        return false;
      }
      seen[g] = 1;
    }
    std::unique_ptr<GridTriple[]> staged(new (std::nothrow) GridTriple[staged_count]);
    if (!staged) {
      reason_ = "allocation";
      return false;
    }
    for (uint64_t i = 0; i < selected_count; ++i) {
      const auto d = descriptor(selected[i]);
      for (int k = 0; k < area; ++k) {
        for (int axis = 0; axis < 3; ++axis) {
          const float v = value(i * area + k, axis);
          if (!std::isfinite(v) || !std::isfinite(d.data[k][axis])) {
            reason_ = "nonfinite";
            return false;
          }
          staged[i * area + k][axis] = v;
        }
      }
    }
    grids_.assign(selected, selected + selected_count);
    area_ = area;
    values_ = std::move(staged);
    reason_ = "prepared";
    return true;
  }

  /* Test the exact native float[3] layout without taking mutable CustomData
   * ownership. No allocations or callbacks inside the copy loop. */
  std::unique_ptr<GridTriple[]> copy_to_scratch() const
  {
    if (!valid()) {
      return {};
    }
    std::unique_ptr<GridTriple[]> scratch(new (std::nothrow) GridTriple[samples()]);
    if (scratch) {
      std::memcpy(scratch.get(), values_.get(), samples() * sizeof(GridTriple));
    }
    return scratch;
  }
};

}  // namespace blender::bke::multires_journal
