/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_region_closure.hh"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace blender::bke::multires_journal;

int main()
{
  auto unchanged = [](int, int, int) { return BoundaryDelta::Unchanged; };
  auto changed = [](int, int, int i) {
    return i >= 0 ? BoundaryDelta::Changed : BoundaryDelta::Unchanged;
  };
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t slots[] = {0, 4};
    assert(p.group(slots, 2, unchanged));
    assert(!p.advance() && p.valid() && p.grids().size() == 1);
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t a[] = {0, 4}, b[] = {5, 8};
    assert(p.group(a, 2, changed));
    assert(p.staged(0) && !p.staged(1) && !p.staged(-1) && !p.staged(5));
    assert(p.group(b, 2, [&](int, int, int i) {
      assert(i == -1);
      return BoundaryDelta::Unchanged;
    }));
    assert(p.advance() && p.grids().size() == 2 && p.staged(1));
    assert(p.group(b, 2, changed));
    assert(p.advance() && p.grids().size() == 3);
    assert(p.group(a, 2, changed) && p.group(b, 2, changed));
    assert(!p.advance() && p.valid());
    assert((p.grids() == std::vector<int>{0, 1, 2}));
  }
  {
    RegionClosure p(5, 4, 4 * 3 * sizeof(float));
    const int64_t slots[] = {0, 4};
    assert(p.seed(0));
    assert(!p.group(slots, 2, changed));
    assert(!p.valid() && std::strcmp(p.reason(), "payload_budget") == 0);
    assert(!p.advance());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(1));
    assert(!p.seed(1) && !p.valid());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t slots[] = {0, 20};
    assert(!p.group(slots, 2, changed) && !p.valid());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t slots[] = {0, 0};
    assert(!p.group(slots, 2, changed) && !p.valid());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t slots[] = {0, 4};
    assert(!p.group(slots, 2, [](int, int, int) { return BoundaryDelta::Changed; }));
    assert(!p.valid());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    const int64_t slots[] = {0, 4};
    assert(!p.group(slots, 2, [](int, int, int) { return BoundaryDelta::Invalid; }));
    assert(!p.valid());
  }
  {
    RegionClosure p(5, 4);
    assert(p.seed(0));
    assert(!p.group(nullptr, RegionClosure::max_members + 1, unchanged));
    assert(!p.valid());
  }
  {
    RegionClosure p(0, 4);
    assert(!p.valid() && !p.seed(0));
    RegionClosure q(5, 4, RegionClosure::payload_budget + 1);
    assert(!q.valid());
  }
  std::puts("T1532_REGION_CLOSURE_REFERENCE_PASS cases=10");
}
