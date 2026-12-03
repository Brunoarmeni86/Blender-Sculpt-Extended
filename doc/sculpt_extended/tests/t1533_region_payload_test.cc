/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_region_payload.hh"

#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_journal;

int main()
{
  GridTriple original[3][4] = {};
  GridTriple staged[8] = {};
  staged[0][0] = 0.125f;
  staged[7][2] = -0.0f;
  int grids[] = {2, 0};
  PreparedRegionPayload p;
  const auto desc = [&](int g) { return GridPayloadView{original[g], 2, 4}; };
  const auto read = [&](uint64_t i, int axis) { return staged[i][axis]; };
  assert(p.prepare(3, 2, 4, grids, 2, 8, desc, read));
  assert(p.valid() && p.samples() == 8 && p.grids()[0] == 2);
  auto scratch = p.copy_to_scratch();
  assert(scratch && std::memcmp(scratch.get(), staged, sizeof(staged)) == 0);
  assert(original[2][0][0] == 0.0f);
  assert(!p.prepare(3, 2, 4, grids, 2, 7, desc, read));
  assert(!p.valid() && !p.copy_to_scratch());
  assert(!p.prepare(3, 2, 4, grids, 2, 8,
                    [&](int g) { return desc(g == 1 ? 2 : g); }, read));
  assert(std::strcmp(p.reason(), "aliased_payload") == 0);
  assert(!p.prepare(3, 2, 4, grids, 2, 8,
                    [&](int g) { return GridPayloadView{original[g], 1, 4}; }, read));
  assert(std::strcmp(p.reason(), "descriptor") == 0);
  int duplicate[] = {2, 2};
  assert(!p.prepare(3, 2, 4, duplicate, 2, 8, desc, read));
  assert(std::strcmp(p.reason(), "selected_grid") == 0);
  assert(!p.prepare(3, 2, 4, grids, 2, 8, desc,
                    [&](uint64_t i, int axis) {
                      return i == 7 ? std::numeric_limits<float>::infinity() : read(i, axis);
                    }));
  assert(std::strcmp(p.reason(), "nonfinite") == 0);
  original[0][0][0] = std::numeric_limits<float>::quiet_NaN();
  assert(!p.prepare(3, 2, 4, grids, 2, 8, desc, read));
  original[0][0][0] = 0;
  assert(!p.prepare(3, 2, 10000000, grids, 2, 20000000, desc, read));
  assert(std::strcmp(p.reason(), "payload_budget") == 0);
  assert(p.prepare(3, 2, 4, grids, 2, 8, desc, read));
  assert(std::memcmp(p.copy_to_scratch().get(), staged, sizeof(staged)) == 0);
  GridTriple destinations[3][4] = {};
  destinations[1][0][0] = 123.0f;
  assert(p.scatter_to_scratch([&](int g) { return destinations[g]; }));
  assert(std::memcmp(destinations[2], staged, 4 * sizeof(GridTriple)) == 0);
  assert(std::memcmp(destinations[0], staged + 4, 4 * sizeof(GridTriple)) == 0);
  assert(destinations[1][0][0] == 123.0f);
  GridTriple failed[3][4] = {};
  assert(!p.scatter_to_scratch([&](int) { return failed[0]; }));
  assert(failed[0][0][0] == 0.0f);
  assert(!p.scatter_to_scratch([&](int g) -> GridTriple * {
    return g == 0 ? nullptr : failed[g];
  }));
  assert(failed[2][0][0] == 0.0f);
  std::puts("T1533_REGION_PAYLOAD_REFERENCE_PASS cases=12");
}
