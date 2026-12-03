/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_sparse_prewrite.hh"
#include "BKE_multires_journal_coverage.hh"

namespace blender::bke::multires_journal {

/* T153.9E1: candidate coverage computation, NOT proof of complete coverage.
 * Uncaptured grids are assumed unchanged solely for this diagnostic. Only
 * an independently enforced complete write barrier could justify that
 * assumption. Never convert this result into a native publication permit.
 * Caller holds quiescent layout and storage access. No global coordinate
 * allocation or read; O(grids + captured grids * area).
 */
struct SparseCoverageCandidate {
  CoverageResult assumed;
  uint64_t captured_grids = 0;
  bool valid = false;
};

template<typename ReadGrid, typename GridJournal, typename Pbvh, typename SampleJournal>
SparseCoverageCandidate compare_sparse_candidate(const SparsePrewrite &storage,
                                                 const Scope &scope,
                                                 uint64_t live_count,
                                                 const ReadGrid &read,
                                                 const GridJournal &journal,
                                                 const Pbvh &pbvh,
                                                 const SampleJournal &sample,
                                                 bool sample_available)
{
  SparseCoverageCandidate out;
  auto &r = out.assumed;
  if (storage.state() != PrewriteState::Armed || !scope.valid() ||
      !(scope == storage.scope())) {
    r.reason = CompareReason::Scope;
    return out;
  }
  const uint64_t count = uint64_t(scope.grids) * uint64_t(scope.area);
  if (live_count != count) {
    r.reason = CompareReason::Layout;
    return out;
  }
  r.samples = count;
  r.sample_checked = sample_available;
  out.captured_grids = storage.captured_count();
  double sum = 0.0, maximum = 0.0;
  /* Iterate grid IDs, not capture order, to preserve the reference
   * floating-point reduction order irrespective of worker scheduling. */
  for (int g = 0; g < scope.grids; ++g) {
    const bool j = journal(g), p = pbvh(g);
    r.journal_outside_pbvh += j && !p;
    const auto *old = storage.original(g);
    if (!old) {
      r.extra_grids += j;
      continue;
    }
    const auto *now = read(g);
    if (!now) {
      r.reason = CompareReason::Layout;
      return out;
    }
    bool grid_changed = false;
    for (int k = 0; k < scope.area; ++k) {
      bool changed = false, finite = true;
      double squared = 0.0;
      for (int a = 0; a < 3; ++a) {
        const float x = old[k][a], y = now[k][a];
        changed |= std::memcmp(&x, &y, sizeof(float)) != 0;
        if (!std::isfinite(x) || !std::isfinite(y)) {
          finite = false;
          continue;
        }
        const double delta = double(y) - double(x);
        squared += delta * delta;
      }
      if (!finite) {
        ++r.nonfinite;
      }
      else {
        sum += squared;
        if (squared > maximum) {
          maximum = squared;
        }
      }
      if (changed) {
        grid_changed = true;
        ++r.changed_samples;
        if (sample_available && !sample(uint64_t(g) * scope.area + k)) {
          ++r.missing_samples;
        }
      }
    }
    if (grid_changed) {
      ++r.changed_grids;
      r.missing_grids += !j;
      r.missing_pbvh += !p;
    }
    else {
      r.extra_grids += j;
    }
  }
  if (r.nonfinite) {
    r.reason = CompareReason::Nonfinite;
    return out;
  }
  r.max_distance = std::sqrt(maximum);
  r.rms_distance = std::sqrt(sum / double(count));
  r.status = (r.missing_grids || r.missing_pbvh || r.missing_samples ||
              r.journal_outside_pbvh) ? CompareStatus::Mismatch : CompareStatus::Covered;
  out.valid = true;
  return out;
}

/* Compare every semantic field, excluding the optimization-only skipped
 * grid statistic. Equal totals alone are not sufficient: the native caller
 * must ALSO verify every captured original against its full baseline. */
inline bool sparse_candidate_matches(const SparseCoverageCandidate &candidate,
                                     const CoverageResult &reference)
{
  const auto &r = candidate.assumed;
  return candidate.valid && r.status == reference.status && r.reason == reference.reason &&
         r.samples == reference.samples && r.changed_samples == reference.changed_samples &&
         r.changed_grids == reference.changed_grids && r.missing_grids == reference.missing_grids &&
         r.missing_pbvh == reference.missing_pbvh && r.missing_samples == reference.missing_samples &&
         r.journal_outside_pbvh == reference.journal_outside_pbvh && r.extra_grids == reference.extra_grids &&
         r.nonfinite == reference.nonfinite && r.sample_checked == reference.sample_checked &&
         r.max_distance == reference.max_distance && r.rms_distance == reference.rms_distance;
}

}  // namespace blender::bke::multires_journal
