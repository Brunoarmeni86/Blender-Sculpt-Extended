/* SPDX-License-Identifier: GPL-2.0-or-later */
// Standalone: c++ -std=c++17 -Wall -Wextra -Werror high_cow01_intern_test.cc -o test && ./test
#include "../intern/multires_high_snapshot_intern.hh"
#include <array>
#include <cassert>
#include <cstdio>

int main()
{
  using blender::bke::multires_layers::resident_high::HighSnapshotInternIndex;
  HighSnapshotInternIndex index;
  const std::array<uint32_t, 3> zero{0, 0, 0};
  const std::array<uint32_t, 3> same{0, 0, 0};
  const std::array<uint32_t, 3> negative_zero{0x80000000u, 0, 0};
  const std::array<uint32_t, 3> nan_a{0x7fc00001u, 0, 0};
  const std::array<uint32_t, 3> nan_b{0x7fc00002u, 0, 0};
  const auto hash = index.fingerprint(zero.data(), sizeof(zero));
  assert(hash == index.fingerprint(same.data(), sizeof(same)));
  assert(!index.find(hash, zero.data(), sizeof(zero)));
  index.remember(hash, zero.data(), sizeof(zero), 7);
  assert(index.find(hash, same.data(), sizeof(same)) == 7);
  assert(!index.find(hash, negative_zero.data(), sizeof(negative_zero)));
  assert(!index.find(hash, same.data(), sizeof(uint32_t)));
  assert(!index.find(hash, nullptr, sizeof(same)));
  // Deliberately force a hash collision and verify exact selection.
  index.remember(hash, nan_a.data(), sizeof(nan_a), 8);
  assert(index.find(hash, nan_a.data(), sizeof(nan_a)) == 8);
  assert(!index.find(hash, nan_b.data(), sizeof(nan_b)));
  assert(index.find(hash, same.data(), sizeof(same)) == 7);
  std::puts("HIGH_COW01 intern index PASS");
}
