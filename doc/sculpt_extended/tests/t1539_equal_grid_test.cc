/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_journal_baseline.hh"
#include <cstdio>
#include <cstdlib>

using namespace blender::bke::multires_journal;
using P = Baseline::Position;
static void check(bool b) { if (!b) std::abort(); }

static void equivalent(const CoverageResult &a, const CoverageResult &b)
{
  check(a.status == b.status && a.reason == b.reason && a.samples == b.samples &&
        a.changed_samples == b.changed_samples && a.changed_grids == b.changed_grids &&
        a.missing_grids == b.missing_grids && a.missing_pbvh == b.missing_pbvh &&
        a.missing_samples == b.missing_samples && a.journal_outside_pbvh == b.journal_outside_pbvh &&
        a.extra_grids == b.extra_grids && a.nonfinite == b.nonfinite &&
        a.sample_checked == b.sample_checked && a.max_distance == b.max_distance &&
        a.rms_distance == b.rms_distance);
}

int main()
{
  const Scope scope{1,2,3,7,3,2};
  for (int c = 0; c < 10; ++c) {
    P before[6] = {{0,1,2},{1,2,3},{3,4,5},{4,5,6},{7,8,9},{8,9,10}};
    if (c == 5) before[4][0] = std::numeric_limits<float>::quiet_NaN();
    Baseline baseline;
    check(baseline.capture(scope,6,[&](uint64_t i)->const P & {return before[i];},false,c != 9)
          == CaptureStatus::Captured);
    P after[6];
    std::memcpy(after,before,sizeof(after));
    if (c == 1 || c == 2 || c == 3 || c == 4) after[0][0] = 0.001f;
    if (c == 6) after[0][0] = -0.0f;
    if (c == 7) after[3][0] = std::numeric_limits<float>::infinity();
    const auto journal = [&](int g){return (g == 0 && c != 2) || (g == 2 && c == 8);};
    const auto pbvh = [&](int g){return g != 0 || c != 3;};
    const auto sample = [&](uint64_t i){return i != 0 || c != 4;};
    const auto read = [&](uint64_t i)->const P & {return baseline.position(i);};
    const auto live = [&](uint64_t i)->const P & {return after[i];};
    const auto fast = compare_coverage(scope,scope,6,6,read,live,journal,pbvh,sample,true,
        baseline_budget,IgnoreMissingSample{},[&](int g){
          return baseline.finite_grid_equal(g,after+g*2,2*sizeof(P));
        });
    const auto slow = compare_coverage(scope,scope,6,6,read,live,journal,pbvh,sample,true);
    equivalent(fast,slow);
    check(fast.skipped_equal_grids == ((c == 5 || c == 9) ? 0u :
          (c == 0 || c == 8) ? 3u : 2u));
    check(!baseline.finite_grid_equal(-1,after,2*sizeof(P)));
    check(!baseline.finite_grid_equal(0,after,sizeof(P)));
    baseline.retire();
    check(!baseline.finite_grid_equal(0,after,2*sizeof(P)));
  }
  std::puts("T1539_EXACT_EQUAL_GRID_PASS cases=10");
}
