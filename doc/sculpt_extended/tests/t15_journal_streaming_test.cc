/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_journal_coverage.hh"

#include <array>
#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_journal;
using Position = std::array<float, 3>;
using Surface = std::array<Position, 6>;

static const Scope scope{1, 2, 3, 7, 3, 2};
static const Surface before{};

static CoverageResult compare(const Surface &after,
                              unsigned journal,
                              unsigned pbvh,
                              unsigned samples,
                              bool sample_available = true,
                              Scope next = scope,
                              uint64_t budget = baseline_budget)
{
  return compare_coverage(
      scope, next, before.size(), after.size(),
      [&](uint64_t i) -> const Position & { return before[i]; },
      [&](uint64_t i) -> const Position & { return after[i]; },
      [&](int i) { return (journal & (1u << i)) != 0; },
      [&](int i) { return (pbvh & (1u << i)) != 0; },
      [&](uint64_t i) { return (samples & (1u << i)) != 0; },
      sample_available, budget);
}

int main()
{
  {
    const auto r = compare(before, 0, 0, 0);
    assert(r.status == CompareStatus::Covered && r.changed_samples == 0);
  }
  {
    auto after = before;
    after[0][0] = 3;
    after[0][1] = 4;
    const auto r = compare(after, 1, 1, 1);
    assert(r.status == CompareStatus::Covered && r.changed_samples == 1);
    assert(r.changed_grids == 1 && r.max_distance == 5);
    assert(std::abs(r.rms_distance - std::sqrt(25.0 / 6)) < 1e-12);
  }
  {
    auto after = before;
    after[0][0] = 1;
    after[2][0] = 2;
    const auto r = compare(after, 1, 3, 1);
    assert(r.status == CompareStatus::Mismatch && r.missing_grids == 1);
    assert(r.missing_samples == 1 && r.missing_pbvh == 0);
  }
  {
    auto after = before;
    after[1][0] = 1;
    after[4][0] = 1;
    const auto r = compare(after, 1, 1, 2);
    assert(r.missing_pbvh == 1 && r.missing_grids == 1);
  }
  {
    auto after = before;
    after[0][0] = after[1][0] = 1;
    const auto r = compare(after, 1, 1, 1);
    assert(r.status == CompareStatus::Mismatch && r.missing_samples == 1);
    assert(r.missing_grids == 0);
  }
  {
    auto after = before;
    after[0][0] = 1;
    const auto r = compare(after, 1, 1, 0, false);
    assert(r.status == CompareStatus::Covered && !r.sample_checked);
  }
  {
    const auto r = compare(before, 2, 2, 0);
    assert(r.status == CompareStatus::Covered && r.extra_grids == 1);
  }
  {
    const auto r = compare(before, 2, 1, 0);
    assert(r.status == CompareStatus::Mismatch && r.journal_outside_pbvh == 1);
  }
  {
    auto after = before;
    after[0][0] = -0.0f;
    const auto r = compare(after, 0, 1, 0);
    assert(r.status == CompareStatus::Mismatch && r.changed_samples == 1);
    assert(r.max_distance == 0 && r.rms_distance == 0);
  }
  {
    auto after = before;
    after[0][0] = std::numeric_limits<float>::quiet_NaN();
    const auto r = compare(after, 1, 1, 1);
    assert(r.status == CompareStatus::Inconclusive &&
           r.reason == CompareReason::Nonfinite && r.nonfinite == 1);
  }
  {
    auto next = scope;
    next.view++;
    assert(compare(before, 0, 0, 0, true, next).reason == CompareReason::Scope);
  }
  {
    auto next = scope;
    next.publication++;
    assert(compare(before, 0, 0, 0, true, next).reason == CompareReason::Scope);
  }
  {
    assert(compare(before, 0, 0, 0, true, scope, 71).reason == CompareReason::Budget);
    assert(compare(before, 0, 0, 0, true, scope, 72).status == CompareStatus::Covered);
  }
  {
    const auto r = compare_coverage(scope, scope, 5, 6,
                                    [](uint64_t) { return Position{}; },
                                    [](uint64_t) { return Position{}; },
                                    [](int) { return false; },
                                    [](int) { return false; },
                                    [](uint64_t) { return false; }, false);
    assert(r.reason == CompareReason::Layout);
  }
  {
    const Scope dense{1, 2, 3, 7, 6144, 4225};
    assert(baseline_fits(dense, 25958400, 12));
    assert(!baseline_fits(dense, 25958400, 24));
    assert(!baseline_fits(dense, 25958399, 12));
  }
  {
    auto after = before;
    after[0][0] = -0.0f;
    after[3][0] = 2.0f;
    after[4][1] = 1.0f;
    int seen = 0;
    const auto r = compare_coverage(
        scope, scope, before.size(), after.size(),
        [&](uint64_t i) -> const Position & { return before[i]; },
        [&](uint64_t i) -> const Position & { return after[i]; },
        [](int) { return true; }, [](int) { return true; },
        [](uint64_t i) { return i == 4; }, true, baseline_budget,
        [&](uint64_t i, int grid, int offset, bool finite, double squared) {
          assert(finite && grid == int(i / 2) && offset == int(i % 2));
          assert((seen == 0 && i == 0 && squared == 0) ||
                 (seen == 1 && i == 3 && squared == 4));
          ++seen;
        });
    assert(seen == 2 && r.status == CompareStatus::Mismatch &&
           r.missing_samples == 2 && r.missing_grids == 0);
  }
  std::puts("T15_JOURNAL_STREAMING_REFERENCE_PASS cases=16");
}
