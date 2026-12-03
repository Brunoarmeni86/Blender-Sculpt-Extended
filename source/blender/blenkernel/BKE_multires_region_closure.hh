/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <vector>

/* T153.2: bounded read-only closure of staged whole grids. Pending grids are
 * not inspected as staged until the next round. A stable plan is a candidate,
 * never publication authority or proof of complete live writer coverage. */
namespace blender::bke::multires_journal {

enum class BoundaryDelta : uint8_t { Unchanged, Changed, Invalid };

class RegionClosure {
 public:
  static constexpr int max_members = 64;
  static constexpr uint64_t visit_limit = 16000000;
  static constexpr int max_rounds = 8;
  static constexpr uint64_t payload_budget = uint64_t(64) * 1024 * 1024;

 private:
  int grids_num_, area_;
  uint64_t max_grids_ = 0, visits_ = 0;
  std::vector<int> stage_index_, grids_, pending_;
  const char *reason_ = nullptr;

  bool reject(const char *reason)
  {
    if (!reason_) {
      reason_ = reason;
    }
    return false;
  }

  bool room() const { return grids_.size() + pending_.size() < max_grids_; }

 public:
  RegionClosure(int grids, int area, uint64_t budget = payload_budget)
      : grids_num_(grids), area_(area)
  {
    if (grids <= 0 || area <= 0 || grids > (4 * 1024 * 1024) / int(sizeof(int)) ||
        budget == 0 || budget > payload_budget) {
      reject("layout_or_budget");
      return;
    }
    max_grids_ = budget / (uint64_t(area) * 3 * sizeof(float));
    stage_index_.assign(grids, -1);
  }

  bool valid() const { return !reason_; }
  const char *reason() const { return reason_ ? reason_ : "none"; }
  uint64_t visits() const { return visits_; }
  const std::vector<int> &grids() const { return grids_; }
  bool staged(int grid) const
  {
    return valid() && grid >= 0 && grid < grids_num_ && stage_index_[grid] >= 0;
  }

  bool seed(int grid)
  {
    if (!valid()) {
      return false;
    }
    if (grid < 0 || grid >= grids_num_ || stage_index_[grid] != -1) {
      return reject("invalid_seed");
    }
    if (!room()) {
      return reject("payload_budget");
    }
    stage_index_[grid] = int(grids_.size());
    grids_.push_back(grid);
    return true;
  }

  template<typename Inspect>
  bool group(const int64_t *slots, int count, const Inspect &inspect)
  {
    if (!valid()) {
      return false;
    }
    if (count < 0 || count > max_members ||
        uint64_t(count) > visit_limit - visits_) {
      return reject("group_or_visit_budget");
    }
    visits_ += count;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
      if (slots[i] < 0 || slots[i] >= int64_t(grids_num_) * area_) {
        return reject("invalid_slot");
      }
      for (int j = 0; j < i; ++j) {
        if (slots[i] == slots[j]) {
          return reject("duplicate_slot");
        }
      }
      const int g = int(slots[i] / area_);
      const int offset = int(slots[i] % area_);
      const int staged = stage_index_[g] >= 0 ? stage_index_[g] : -1;
      const BoundaryDelta value = inspect(g, offset, staged);
      if (value == BoundaryDelta::Invalid ||
          (staged < 0 && value == BoundaryDelta::Changed)) {
        return reject("invalid_stage_evidence");
      }
      changed |= value == BoundaryDelta::Changed;
    }
    if (changed) {
      for (int i = 0; i < count; ++i) {
        const int g = int(slots[i] / area_);
        if (stage_index_[g] == -1) {
          if (!room()) {
            return reject("payload_budget");
          }
          stage_index_[g] = -2; /* Pending, not part of the current stage. */
          pending_.push_back(g);
        }
      }
    }
    return true;
  }

  /* Returns true if another staging round is needed. A false result can
   * mean stable or rejected; callers must check valid(). */
  bool advance()
  {
    if (!valid() || pending_.empty()) {
      return false;
    }
    for (const int g : pending_) {
      stage_index_[g] = int(grids_.size());
      grids_.push_back(g);
    }
    pending_.clear();
    return true;
  }
};

}  // namespace blender::bke::multires_journal
