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
  std::vector<GridPayloadView> descriptors_;
  int area_ = 0;
  const char *reason_ = "unprepared";

 public:
  static constexpr uint64_t budget = uint64_t(64) * 1024 * 1024;
  bool valid() const { return bool(values_); }
  const char *reason() const { return reason_; }
  const std::vector<int> &grids() const { return grids_; }
  uint64_t samples() const { return uint64_t(grids_.size()) * area_; }

  /* Observation only: the caller must keep storage alive and quiescent.
   * Check all descriptors, including excluded grids, before reuse. */
  template<typename ReadDescriptor>
  bool descriptors_match(const ReadDescriptor &descriptor) const
  {
    if (!valid()) {
      return false;
    }
    for (size_t g = 0; g < descriptors_.size(); ++g) {
      const auto d = descriptor(int(g));
      const auto &expected = descriptors_[g];
      if (d.data != expected.data || d.level != expected.level || d.area != expected.area) {
        return false;
      }
    }
    return true;
  }
  const GridTriple *observed_data(int grid) const
  {
    return valid() && grid >= 0 && size_t(grid) < descriptors_.size() ?
               descriptors_[grid].data : nullptr;
  }

  template<typename ReadDescriptor, typename ReadValue>
  bool prepare(int grids_num, int level, int area,
               const int *selected, uint64_t selected_count, uint64_t staged_count,
               const ReadDescriptor &descriptor, const ReadValue &value)
  {
    values_.reset();
    grids_.clear();
    descriptors_.clear();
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
    std::vector<GridPayloadView> descriptors;
    descriptors.reserve(grids_num);
    for (int g = 0; g < grids_num; ++g) {
      const GridPayloadView d = descriptor(g);
      const uintptr_t start = reinterpret_cast<uintptr_t>(d.data);
      if (!d.data || d.level != level || d.area != area ||
          start % alignof(float) || grid_bytes > std::numeric_limits<uintptr_t>::max() - start) {
        reason_ = "descriptor";
        return false;
      }
      ranges.push_back({start, start + uintptr_t(grid_bytes)});
      descriptors.push_back(d);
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
      const auto &expected = descriptors[selected[i]];
      if (d.data != expected.data || d.level != expected.level || d.area != expected.area) {
        reason_ = "descriptor_changed";
        return false;
      }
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
    /* A callback may have changed another descriptor after its initial
     * validation. Recheck excluded grids too before publishing the stage. */
    for (int g = 0; g < grids_num; ++g) {
      const auto d = descriptor(g);
      const auto &expected = descriptors[g];
      if (d.data != expected.data || d.level != expected.level || d.area != expected.area) {
        reason_ = "descriptor_changed";
        return false;
      }
    }
    grids_.assign(selected, selected + selected_count);
    descriptors_ = std::move(descriptors);
    area_ = area;
    values_ = std::move(staged);
    reason_ = "prepared";
    return true;
  }

  /* Move the already validated candidate into a transaction after the final
   * descriptor check. No second allocation or copy of the candidate. Keep
   * grid IDs for commit/fatal evidence; consuming makes descriptor and scratch
   * operations unavailable, as valid() now becomes false. */
  std::unique_ptr<GridTriple[]> take_values_for_transaction()
  {
    if (!valid()) {
      return {};
    }
    reason_ = "transferred";
    return std::move(values_);
  }

  /* Consume prepared payload metadata after a fatal transaction. Native
   * addresses are discarded, not exported. */
  std::vector<int> take_grid_ids_for_recovery()
  {
    values_.reset();
    descriptors_.clear();
    area_ = 0;
    reason_ = "consumed";
    return std::move(grids_);
  }

  /* All destinations must be scratch owned by the caller in this phase.
   * Resolve and validate every destination before the first byte is copied.
   * No allocations, lookup, callbacks or failure branch in the copy loop.
   * This helper is not a live-storage transaction or ownership proof. */
  template<typename ScratchDestination>
  bool scatter_to_scratch(const ScratchDestination &destination) const
  {
    if (!valid()) {
      return false;
    }
    const uintptr_t bytes = uintptr_t(area_) * sizeof(GridTriple);
    const uintptr_t source = reinterpret_cast<uintptr_t>(values_.get());
    if (samples() * sizeof(GridTriple) > std::numeric_limits<uintptr_t>::max() - source) {
      return false;
    }
    const uintptr_t source_end = source + uintptr_t(samples() * sizeof(GridTriple));
    std::vector<GridTriple *> targets;
    std::vector<uintptr_t> addresses;
    targets.reserve(grids_.size());
    addresses.reserve(grids_.size());
    for (const int g : grids_) {
      GridTriple *dst = destination(g);
      const uintptr_t addr = reinterpret_cast<uintptr_t>(dst);
      if (!dst || addr % alignof(float) ||
          bytes > std::numeric_limits<uintptr_t>::max() - addr ||
          (addr < source_end && source < addr + bytes)) {
        return false;
      }
      targets.push_back(dst);
      addresses.push_back(addr);
    }
    std::sort(addresses.begin(), addresses.end());
    for (size_t i = 1; i < addresses.size(); ++i) {
      if (addresses[i - 1] + bytes > addresses[i]) {
        return false;
      }
    }
    for (size_t i = 0; i < targets.size(); ++i) {
      std::memcpy(targets[i], values_.get() + i * area_, bytes);
    }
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
