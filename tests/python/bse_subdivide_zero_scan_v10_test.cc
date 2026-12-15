/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_subdivide_work_v01.hh"

#include <cassert>
#include <cstdio>
#include <random>

using namespace blender::bke::multires_layers::subdivide_work_v01;

static void check(const float (*values)[3], const int count)
{
  ZeroScanV10 scan;
  for (int i = 0; i < count; ++i) {
    for (int axis = 0; axis < 3; ++axis) {
      scan.add(values[i][axis]);
    }
  }
  assert(scan.all_zero() == exactly_zero(values, count));
}

int main()
{
  float values[257][3] = {};
  check(values, 0);
  check(values, 257);
  const uint32_t special[] = {0u, 0x80000000u, 1u, 0x80000001u,
                             0x007fffffu, 0x00800000u, 0x3f800000u,
                             0x7f800000u, 0xff800000u, 0x7fc00000u, 0x7f800001u};
  for (uint32_t bits : special) {
    std::memcpy(&values[256][2], &bits, sizeof(bits));
    check(values, 257);
  }
  std::mt19937 rng(170510);
  for (int run = 0; run < 2000; ++run) {
    for (auto &point : values) {
      for (float &value : point) {
        const uint32_t bits = (run % 3 == 0) ? (rng() & 0x80000000u) : uint32_t(rng());
        std::memcpy(&value, &bits, sizeof(bits));
      }
    }
    check(values, int(rng() % 258));
  }
  std::puts("V10 ZERO SCAN PASS: special values and 2000 seeded raw-bit cases");
}
