/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_region_transaction.hh"
#include <cstdio>
#include <cstdlib>

using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }

int main()
{
  GridTriple grids[3][2] = {{{1,2,3},{4,5,6}},{{7,8,9},{10,11,12}},{{13,14,15},{16,17,18}}};
  GridTriple original[3][2];
  std::memcpy(original, grids, sizeof(grids));
  const int selected[] = {2,0};
  auto descriptor = [&](int g) { return GridPayloadView{grids[g], 1, 2}; };
  auto value = [](uint64_t i, int axis) { return float(100 + i * 3 + axis); };
  auto dest = [&](int g) -> GridTriple * { return grids[g]; };
  auto prepare = [&](RegionTransaction &tx) {
    return tx.prepare(3, 1, 2, selected, 2, 4, descriptor, value);
  };
  {
    RegionTransaction tx;
    check(prepare(tx));
    check(tx.commit(dest, true) == RegionCommitResult::RolledBack);
    check(std::memcmp(original, grids, sizeof(grids)) == 0);
    check(tx.commit(dest) == RegionCommitResult::Refused);
  }
  {
    RegionTransaction tx;
    check(prepare(tx));
    check(tx.commit([&](int g) -> GridTriple * { return g == 0 ? nullptr : grids[g]; }) ==
          RegionCommitResult::Refused);
    check(std::memcmp(original, grids, sizeof(grids)) == 0);
  }
  {
    RegionTransaction tx;
    check(prepare(tx));
    grids[0][0][0] += 1;
    check(tx.commit(dest) == RegionCommitResult::Refused);
    check(std::memcmp(original[2], grids[2], sizeof(grids[2])) == 0);
    std::memcpy(grids, original, sizeof(grids));
  }
  {
    RegionTransaction tx;
    check(!tx.prepare(3, 1, 2, selected, 2, 4,
                     [&](int g) { return descriptor(g == 1 ? 0 : g); }, value));
    check(tx.commit(dest) == RegionCommitResult::Refused);
  }
  {
    RegionTransaction tx;
    check(prepare(tx));
    check(tx.commit(dest) == RegionCommitResult::Committed);
    check(std::memcmp(original[1], grids[1], sizeof(grids[1])) == 0);
    for (int i = 0; i < 2; ++i) for (int k = 0; k < 2; ++k)
      for (int a = 0; a < 3; ++a) check(grids[selected[i]][k][a] == value(i*2+k,a));
  }
  std::puts("T1535_TRANSACTION_STANDALONE_PASS cases=5");
}
