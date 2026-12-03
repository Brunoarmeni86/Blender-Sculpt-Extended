/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_region_payload.hh"

namespace blender::bke::multires_journal {

/* A prepared byte transaction, not a proof of live ownership. Caller owns the
 * quiescent publication boundary, validates CustomData sharing and tags its
 * revision before committing. No allocation or callback during the copy loop. */
enum class RegionCommitResult { Refused, Committed, RolledBack, Fatal };

class RegionTransaction {
  PreparedRegionPayload payload_;
  std::unique_ptr<GridTriple[]> old_, next_;
  std::vector<const GridTriple *> expected_;
  std::vector<GridTriple *> destinations_;
  size_t bytes_ = 0;
  bool ready_ = false;

 public:
  template<typename Descriptor, typename Value>
  bool prepare(int grids, int level, int area, const int *selected,
               uint64_t selected_count, uint64_t staged_count,
               const Descriptor &descriptor, const Value &value)
  {
    ready_ = false;
    old_.reset();
    next_.reset();
    expected_.clear();
    destinations_.clear();
    if (!payload_.prepare(grids, level, area, selected, selected_count, staged_count,
                          descriptor, value)) {
      return false;
    }
    bytes_ = size_t(area) * sizeof(GridTriple);
    next_ = payload_.copy_to_scratch();
    old_.reset(new (std::nothrow) GridTriple[staged_count]);
    if (!next_ || !old_) {
      return false;
    }
    expected_.resize(selected_count);
    destinations_.resize(selected_count);
    for (size_t i = 0; i < selected_count; ++i) {
      const auto d = descriptor(selected[i]);
      expected_[i] = d.data;
      std::memcpy(old_.get() + i * area, d.data, bytes_);
    }
    ready_ = true;
    return true;
  }

  /* Resolve every destination, revalidate old contents, then perform a
   * bounded copy and readback. The fault switch is fixture-only. A refusal
   * never changes payload; a rollback restores and checks every selected grid.
   * A transaction is single-use, including refusal. */
  template<typename Destination>
  RegionCommitResult commit(const Destination &destination, bool inject_after_first = false)
  {
    if (!ready_) {
      return RegionCommitResult::Refused;
    }
    ready_ = false;
    const auto &ids = payload_.grids();
    const size_t area = bytes_ / sizeof(GridTriple);
    for (size_t i = 0; i < ids.size(); ++i) {
      GridTriple *dst = destination(ids[i]);
      if (!dst || dst != expected_[i] ||
          std::memcmp(dst, old_.get() + i * area, bytes_) != 0) {
        return RegionCommitResult::Refused;
      }
      destinations_[i] = dst;
    }
    size_t written = 0;
    bool ok = true;
    for (size_t i = 0; i < ids.size(); ++i) {
      std::memcpy(destinations_[i], next_.get() + i * area, bytes_);
      ++written;
      if (inject_after_first && written == 1) {
        ok = false;
        break;
      }
    }
    if (ok) {
      for (size_t i = 0; i < ids.size(); ++i) {
        if (std::memcmp(destinations_[i], next_.get() + i * area, bytes_) != 0) {
          ok = false;
          break;
        }
      }
    }
    if (ok) {
      return RegionCommitResult::Committed;
    }
    for (size_t i = 0; i < written; ++i) {
      std::memcpy(destinations_[i], old_.get() + i * area, bytes_);
    }
    for (size_t i = 0; i < ids.size(); ++i) {
      if (std::memcmp(destinations_[i], old_.get() + i * area, bytes_) != 0) {
        return RegionCommitResult::Fatal;
      }
    }
    return RegionCommitResult::RolledBack;
  }
};

}  // namespace blender::bke::multires_journal
