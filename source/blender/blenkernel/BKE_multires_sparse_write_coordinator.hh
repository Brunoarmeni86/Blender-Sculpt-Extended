/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <mutex>
#include <shared_mutex>
#include "BKE_multires_sparse_prewrite.hh"

namespace blender::bke::multires_journal {

/* T153.9D standalone lease prototype, not wired to native CCG. A shared
 * epoch lock pins the scope and layout through capture AND mutation; sorted
 * shard locks serialize colliding grids; a short metadata lock protects
 * existing SparsePrewrite (including first-copy cost). No global mutation lock.
 *
 * The callback may only access the granted destination grids; no pointer
 * escapes, reentrant coordinator calls, or cross-grid reads without a lease.
 * Caller must route every native position access through a compatible
 * contract before using sparse coverage as authority. Not a complete barrier.
 */
enum class QuiescentCommit { Busy, Invalid, Refused, Committed };

class SparseWriteCoordinator {
  static constexpr size_t shard_count = 64;
  mutable std::shared_mutex epoch_mutex_;
  std::array<std::mutex, shard_count> shards_;
  std::mutex metadata_mutex_;
  SparsePrewrite storage_;

  static size_t shard(int g) { return size_t(g) % shard_count; }

 public:
  /* Busy is not a successful boundary. Never retire or publish when busy.
   * Caller must establish verified clean binding and actual quiescence. */
  bool try_arm_clean(const Scope &scope,
                     uint64_t budget = SparsePrewrite::default_budget)
  {
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_, std::try_to_lock);
    return epoch.owns_lock() && storage_.arm_clean(scope, budget);
  }

  bool try_retire_after_verified_boundary()
  {
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_, std::try_to_lock);
    if (!epoch.owns_lock()) {
      return false;
    }
    storage_.retire_after_verified_boundary();
    return true;
  }

  /* Only invoke the mutation on a successful acquisition. If capture is
   * refused, the old bytes remain intact; caller must explicitly choose a
   * conservative route or reject the write. Caller supplies a valid grid
   * pointer/layout pinned by the surrounding native lifetime contract. */
  template<typename Position, typename Mutate>
  bool with_grid_write(const Scope &scope, int grid, Position *live,
                       uint64_t samples, const Mutate &mutate)
  {
    std::shared_lock<std::shared_mutex> epoch(epoch_mutex_);
    if (grid < 0 || grid >= scope.grids) {
      std::lock_guard<std::mutex> meta(metadata_mutex_);
      storage_.unknown_before_write();
      return false;
    }
    std::unique_lock<std::mutex> lock(shards_[shard(grid)]);
    {
      std::lock_guard<std::mutex> meta(metadata_mutex_);
      if (storage_.capture_before(scope, grid, live, samples) == PrewriteResult::Refused) {
        return false;
      }
    }
    mutate(live, samples);
    return true;
  }

  /* Two destination grids (e.g. seam pair), acquired in deterministic shard
   * order. Capture BOTH before either changes. For same-grid pairs the
   * supplied base pointers must be identical; acquire just one lock. */
  template<typename Position, typename Mutate>
  bool with_pair_write(const Scope &scope, int a, Position *pa,
                       int b, Position *pb, uint64_t samples, const Mutate &mutate)
  {
    std::shared_lock<std::shared_mutex> epoch(epoch_mutex_);
    if (a < 0 || b < 0 || a >= scope.grids || b >= scope.grids ||
        ((a == b) != (pa == pb))) {
      std::lock_guard<std::mutex> meta(metadata_mutex_);
      storage_.unknown_before_write();
      return false;
    }
    const size_t first = std::min(shard(a), shard(b));
    const size_t second = std::max(shard(a), shard(b));
    std::unique_lock<std::mutex> lock_first(shards_[first]);
    std::unique_lock<std::mutex> lock_second;
    if (first != second) {
      lock_second = std::unique_lock<std::mutex>(shards_[second]);
    }
    {
      std::lock_guard<std::mutex> meta(metadata_mutex_);
      if (storage_.capture_before(scope, a, pa, samples) == PrewriteResult::Refused ||
          storage_.capture_before(scope, b, pb, samples) == PrewriteResult::Refused) {
        return false;
      }
    }
    mutate(pa, pb, samples);
    return true;
  }

  /* Explicit unsupported writer: invalidate BEFORE the operation; exclusive
   * epoch lease prevents overlap with instrumented readers/writers.
   * Does not certify the legacy operation, nor grant sparse authority. */
  template<typename Mutate>
  void with_unknown_write(const Mutate &mutate)
  {
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_);
    storage_.unknown_before_write();
    mutate();
  }

  /* Inspect only in exclusive quiescence, never return borrowed storage.
   * The inspector must not reenter, mutate or retain any references. */
  template<typename Inspect>
  bool try_inspect(const Inspect &inspect)
  {
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_, std::try_to_lock);
    if (!epoch.owns_lock()) {
      return false;
    }
    inspect(std::as_const(storage_));
    return true;
  }

  /* Same exclusive epoch for net comparison. On a busy interval leave
   * output invalid; never reuse an earlier successful comparison. */
  template<typename ReadGrid, typename Observer>
  bool try_compare(const Scope &scope, const ReadGrid &read,
                   const Observer &observe, PrewriteDelta &out)
  {
    out = {};
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_, std::try_to_lock);
    if (!epoch.owns_lock()) {
      return false;
    }
    out = storage_.compare_captured(scope, read, observe);
    return true;
  }

  /* T153.9D2: a comparison followed by an independent publication call
   * would release the epoch lock in between (TOCTOU). Keep the exclusive
   * lease across comparison, independent validation, publication and
   * retirement. The caller must establish complete native writer coverage,
   * validate independent storage/evaluator invariants and handle rollback.
   * This prototype never authorizes publication based on delta.valid alone.
   *
   * A false publication result preserves the original snapshots for retry;
   * the callback must already have restored any external mutations or
   * explicitly arrange fatal handling. It must not reenter this coordinator.
   * A successful callback certifies a new independently verified boundary.
   */
  template<typename ReadGrid, typename Observer, typename Publish>
  QuiescentCommit try_commit_quiescent(const Scope &scope,
                                       const ReadGrid &read,
                                       const Observer &observe,
                                       const Publish &publish)
  {
    std::unique_lock<std::shared_mutex> epoch(epoch_mutex_, std::try_to_lock);
    if (!epoch.owns_lock()) {
      return QuiescentCommit::Busy;
    }
    const auto delta = storage_.compare_captured(scope, read, observe);
    if (!delta.valid) {
      return QuiescentCommit::Invalid;
    }
    if (!publish(std::as_const(storage_), delta)) {
      return QuiescentCommit::Refused;
    }
    storage_.retire_after_verified_boundary();
    return QuiescentCommit::Committed;
  }
};

}  // namespace blender::bke::multires_journal
