/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_region_payload.hh"

namespace blender::bke::multires_journal {

/* A prepared byte transaction, not a proof of live ownership. Caller owns the
 * quiescent publication boundary, validates CustomData sharing and tags its
 * revision before committing. No allocation or callback during the copy loop. */
enum class RegionCommitResult { Refused, Committed, RolledBack, Fatal };

/* Pointer-free evidence, not a recovery command. Arrays own independent
 * bytes, never borrow native displacement storage. */
struct RegionRecoveryEvidence {
  int grid_count = 0, level = 0, area = 0;
  std::vector<int> grids;
  std::unique_ptr<GridTriple[]> original, candidate;
  bool valid() const
  {
    return grid_count > 0 && level > 0 && area > 0 && !grids.empty() &&
           original && candidate &&
           grids.size() <= size_t(grid_count) &&
           uint64_t(grids.size()) * uint64_t(area) <=
               PreparedRegionPayload::budget / sizeof(GridTriple);
  }
  uint64_t payload_bytes() const
  {
    return valid() ? uint64_t(grids.size()) * area * sizeof(GridTriple) * 2 : 0;
  }
};

class RegionTransaction {
  PreparedRegionPayload payload_;
  std::unique_ptr<GridTriple[]> old_, next_;
  std::vector<const GridTriple *> expected_;
  std::vector<GridTriple *> destinations_;
  size_t bytes_ = 0;
  bool ready_ = false, fatal_ = false;
  int grid_count_ = 0, level_ = 0, area_ = 0;

 public:
  template<typename Descriptor, typename Value>
  bool prepare(int grids, int level, int area, const int *selected,
               uint64_t selected_count, uint64_t staged_count,
               const Descriptor &descriptor, const Value &value)
  {
    /* Do not discard unclaimed first-failure evidence by preparing again. */
    if (fatal_) {
      return false;
    }
    ready_ = false;
    grid_count_ = grids;
    level_ = level;
    area_ = area;
    old_.reset();
    next_.reset();
    expected_.clear();
    destinations_.clear();
    if (!payload_.prepare(grids, level, area, selected, selected_count, staged_count,
                          descriptor, value)) {
      return false;
    }
    bytes_ = size_t(area) * sizeof(GridTriple);
    old_.reset(new (std::nothrow) GridTriple[staged_count]);
    if (!old_) {
      return false;
    }
    expected_.resize(selected_count);
    destinations_.resize(selected_count);
    if (!payload_.descriptors_match(descriptor)) {
      return false;
    }
    for (size_t i = 0; i < selected_count; ++i) {
      const auto d = descriptor(selected[i]);
      if (!d.data || d.data != payload_.observed_data(selected[i]) ||
          d.level != level || d.area != area) {
        return false;
      }
      /* Validate original bytes again: the earlier stage was only a
       * candidate, not an immutable snapshot of the native source. */
      for (int k = 0; k < area; ++k) {
        for (int axis = 0; axis < 3; ++axis) {
          if (!std::isfinite(d.data[k][axis])) {
            return false;
          }
        }
      }
      expected_[i] = d.data;
      std::memcpy(old_.get() + i * area, d.data, bytes_);
    }
    if (!payload_.descriptors_match(descriptor)) {
      return false;
    }
    next_ = payload_.take_values_for_transaction();
    if (!next_) {
      return false;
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
    return commit_impl<false>(destination, [] { return true; }, [] { return true; },
                              inject_after_first);
  }

  /* T153.8 standalone extension. Caller prepares the replacement evaluator
   * before entering this operation and retains the old binding until success.
   * publish() is a reversible, nonthrowing installation + postcondition check;
   * restore() reinstalls and verifies the old external state after the bytes
   * have been restored, even when publish() returned false partway through.
   * Neither callback may replace/resize/free destination storage or expose
   * partially published state to readers. Fatal means NO global fallback.
   * The caller may finalize/release the old binding only after Committed.
   * Revision counters must never be rewound. This is not native authority.
   */
  template<typename Destination, typename Publish, typename Restore>
  RegionCommitResult commit_with_publication(const Destination &destination,
                                              const Publish &publish,
                                              const Restore &restore,
                                              bool inject_after_first = false)
  {
    return commit_impl<true>(destination, publish, restore, inject_after_first);
  }

  /* One-shot ownership transfer after Fatal. No new sample allocation,
   * no native pointers and no reads of live storage. */
  RegionRecoveryEvidence take_fatal_evidence()
  {
    if (!fatal_) {
      return {};
    }
    fatal_ = false;
    RegionRecoveryEvidence result;
    result.grid_count = grid_count_;
    result.level = level_;
    result.area = area_;
    result.grids = payload_.take_grid_ids_for_recovery();
    result.original = std::move(old_);
    result.candidate = std::move(next_);
    expected_.clear();
    destinations_.clear();
    return result;
  }

 private:
  RegionCommitResult fatal()
  {
    fatal_ = true;
    return RegionCommitResult::Fatal;
  }

  template<bool External, typename Destination, typename Publish, typename Restore>
  RegionCommitResult commit_impl(const Destination &destination,
                                 const Publish &publish,
                                 const Restore &restore,
                                 bool inject_after_first)
  {
    if (!ready_) {
      return RegionCommitResult::Refused;
    }
    ready_ = false;
    const auto &ids = payload_.grids();
    const size_t area = bytes_ / sizeof(GridTriple);
    for (size_t i = 0; i < ids.size(); ++i) {
      GridTriple *dst = nullptr;
      try {
        dst = destination(ids[i]);
      }
      catch (...) {
        /* No transaction stores have happened yet. */
        return RegionCommitResult::Refused;
      }
      if (!dst || dst != expected_[i]) {
        return RegionCommitResult::Refused;
      }
      destinations_[i] = dst;
    }
    /* Resolve all destinations before comparing original bytes. A later
     * lookup must not silently invalidate an earlier byte comparison.
     * Caller still guarantees storage lifetime and quiescence. */
    for (size_t i = 0; i < ids.size(); ++i) {
      if (std::memcmp(destinations_[i], old_.get() + i * area, bytes_) != 0) {
        return RegionCommitResult::Refused;
      }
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
    bool external_started = false;
    const auto same_destinations = [&]() {
      for (size_t i = 0; i < ids.size(); ++i) {
        try {
          if (destination(ids[i]) != destinations_[i]) {
            return false;
          }
        }
        catch (...) {
          /* Called only after byte publication; unknown binding is fatal. */
          return false;
        }
      }
      return true;
    };
    if constexpr (External) {
      if (ok) {
        external_started = true;
        try {
          ok = publish();
        }
        catch (...) {
          /* Callback contract was violated after the first native store.
           * Do not assume it is safe to restore or fall back. Retain the
           * originals/candidate and let the caller quarantine the owner. */
          return fatal();
        }
        /* Re-resolve before dereferencing any saved pointer: a callback
         * violating the pinned-storage contract is a fatal refusal, never
         * a rollback through a stale address. */
        if (!same_destinations()) {
          return fatal();
        }
        if (ok) {
          for (size_t i = 0; i < ids.size(); ++i) {
            if (std::memcmp(destinations_[i], next_.get() + i * area, bytes_) != 0) {
              ok = false;
              break;
            }
          }
        }
      }
    }
    if (ok) {
      return RegionCommitResult::Committed;
    }
    for (size_t i = 0; i < written; ++i) {
      std::memcpy(destinations_[i], old_.get() + i * area, bytes_);
    }
    if constexpr (External) {
      if (external_started) {
        bool restored = false;
        try {
          restored = restore();
        }
        catch (...) {
          return fatal();
        }
        if (!same_destinations() || !restored) {
          return fatal();
        }
      }
    }
    for (size_t i = 0; i < ids.size(); ++i) {
      if (std::memcmp(destinations_[i], old_.get() + i * area, bytes_) != 0) {
        return fatal();
      }
    }
    return RegionCommitResult::RolledBack;
  }
};

}  // namespace blender::bke::multires_journal
