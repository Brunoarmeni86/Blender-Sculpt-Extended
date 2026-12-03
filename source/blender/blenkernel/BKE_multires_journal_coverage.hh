/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#include "BKE_multires_journal_observation.hh"

/* Independent, allocation-free position comparison. Caller owns one immutable
 * baseline and the quiescent live view; both must have identical indexing.
 * No storage write, fallback selection or publication authorization. */
namespace blender::bke::multires_journal {

enum class CompareStatus : uint8_t { Inconclusive, Covered, Mismatch };
enum class CompareReason : uint8_t { None, Scope, Layout, Budget, Nonfinite };
inline constexpr uint64_t baseline_budget = uint64_t(384) * 1024 * 1024;

struct CoverageResult {
  CompareStatus status = CompareStatus::Inconclusive;
  CompareReason reason = CompareReason::None;
  uint64_t samples = 0, changed_samples = 0, changed_grids = 0;
  uint64_t missing_grids = 0, missing_pbvh = 0, missing_samples = 0;
  uint64_t journal_outside_pbvh = 0, extra_grids = 0;
  uint64_t nonfinite = 0, skipped_equal_grids = 0;
  bool sample_checked = false;
  double max_distance = 0.0, rms_distance = 0.0;
};

inline bool baseline_fits(const Scope &scope,
                          uint64_t count,
                          uint64_t bytes_per_sample,
                          uint64_t budget = baseline_budget)
{
  return scope.valid() && bytes_per_sample > 0 &&
         count == uint64_t(scope.grids) * uint64_t(scope.area) &&
         count <= budget / bytes_per_sample;
}

/* Each position accessor returns an indexable triple of float components.
 * Grid/sample predicates refer to actual journal/PBVH observations, not the
 * consumer's already narrowed candidate set. All inputs are read-only.
 * Baseline budget is payload only, not allocator or total process memory.
 * A Covered result covers NET coordinate changes in this interval only. */
struct IgnoreMissingSample {
  void operator()(uint64_t, int, int, bool, double) const {}
};

/* Optional fast equality predicate MUST prove that every component in
 * the complete grid is finite and byte-identical to the immutable baseline.
 * A hash, dirty bit, or partial comparison is not sufficient. */
struct NoFiniteEqualGrid {
  bool operator()(int) const { return false; }
};

template<typename Before, typename After, typename GridJournal, typename Pbvh,
         typename SampleJournal, typename MissingObserver = IgnoreMissingSample,
         typename FiniteEqualGrid = NoFiniteEqualGrid>
CoverageResult compare_coverage(const Scope &before_scope,
                                const Scope &after_scope,
                                uint64_t before_count,
                                uint64_t after_count,
                                const Before &before,
                                const After &after,
                                const GridJournal &journal,
                                const Pbvh &pbvh,
                                const SampleJournal &sample,
                                bool sample_available,
                                uint64_t budget = baseline_budget,
                                const MissingObserver &on_missing = {},
                                const FiniteEqualGrid &finite_equal_grid = {})
{
  static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
  CoverageResult out;
  if (!before_scope.valid() || !(before_scope == after_scope)) {
    out.reason = CompareReason::Scope;
    return out;
  }
  const uint64_t count = uint64_t(before_scope.grids) * uint64_t(before_scope.area);
  if (before_count != count || after_count != count) {
    out.reason = CompareReason::Layout;
    return out;
  }
  if (!baseline_fits(before_scope, count, 3 * sizeof(float), budget)) {
    out.reason = CompareReason::Budget;
    return out;
  }

  out.samples = count;
  out.sample_checked = sample_available;
  double squared_sum = 0.0, squared_max = 0.0;
  for (int grid = 0; grid < before_scope.grids; ++grid) {
    const bool journal_grid = journal(grid);
    const bool pbvh_grid = pbvh(grid);
    if (journal_grid && !pbvh_grid) {
      ++out.journal_outside_pbvh;
    }
    if (finite_equal_grid(grid)) {
      ++out.skipped_equal_grids;
      out.extra_grids += journal_grid;
      continue;
    }
    bool grid_changed = false;
    for (int offset = 0; offset < before_scope.area; ++offset) {
      const uint64_t i = uint64_t(grid) * uint64_t(before_scope.area) + uint64_t(offset);
      const auto &a = before(i);
      const auto &b = after(i);
      bool changed = false, finite = true;
      double squared = 0.0;
      for (int axis = 0; axis < 3; ++axis) {
        const float x = a[axis], y = b[axis];
        changed |= std::memcmp(&x, &y, sizeof(float)) != 0;
        if (!std::isfinite(x) || !std::isfinite(y)) {
          finite = false;
          continue;
        }
        const double delta = double(y) - double(x);
        squared += delta * delta;
      }
      if (!finite) {
        ++out.nonfinite;
      }
      else {
        squared_sum += squared;
        if (squared > squared_max) {
          squared_max = squared;
        }
      }
      if (changed) {
        grid_changed = true;
        ++out.changed_samples;
        if (sample_available && !sample(i)) {
          ++out.missing_samples;
          on_missing(i, grid, offset, finite, squared);
        }
      }
    }
    if (grid_changed) {
      ++out.changed_grids;
      if (!journal_grid) {
        ++out.missing_grids;
      }
      if (!pbvh_grid) {
        ++out.missing_pbvh;
      }
    }
    else if (journal_grid) {
      ++out.extra_grids;
    }
  }
  if (out.nonfinite) {
    out.reason = CompareReason::Nonfinite;
    return out; /* Distances are intentionally not reported for invalid data. */
  }
  out.max_distance = std::sqrt(squared_max);
  out.rms_distance = std::sqrt(squared_sum / double(count));
  out.status = (out.missing_grids || out.missing_pbvh || out.missing_samples ||
                out.journal_outside_pbvh) ? CompareStatus::Mismatch : CompareStatus::Covered;
  return out;
}

}  // namespace blender::bke::multires_journal
