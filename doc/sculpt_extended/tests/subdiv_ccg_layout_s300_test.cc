/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "subdiv_ccg_layout_s300.hh"

#include <cassert>
#include <cstdio>
#include <limits>

using blender::bke::subdiv_ccg_s300::checked_layout;

int main()
{
  constexpr int max = std::numeric_limits<int>::max();
  static_assert(checked_layout(3, 0).valid);
  static_assert(checked_layout(3, 1).side == 2);
  static_assert(checked_layout(3, 1).area == 4);
  static_assert(checked_layout(257, 18028).samples == 16641LL * 18028);
  static_assert(checked_layout(257, 18028).samples > 300000000);
  static_assert(checked_layout(257, 18028).valid);
  static_assert(checked_layout(8193, 4).valid);
  static_assert(checked_layout(3, max / 4).valid);
  static_assert(!checked_layout(3, int64_t(max) / 4 + 1).valid);
  static_assert(!checked_layout(3, int64_t(max) + 1).valid);
  static_assert(!checked_layout(3, -1).valid);
  static_assert(!checked_layout(2, 1).valid);
  static_assert(!checked_layout(4, 1).valid);
  static_assert(!checked_layout(65537, 1).valid);
  static_assert(!checked_layout(max, 1).valid);
  static_assert(!checked_layout(std::numeric_limits<int>::min(), 1).valid);
  for (int level = 1; level <= 15; ++level) {
    const int resolution = (1 << level) + 1;
    const auto one = checked_layout(resolution, 1);
    assert(one.valid);
    const int64_t boundary = max / one.area;
    assert(checked_layout(resolution, boundary).valid);
    assert(!checked_layout(resolution, boundary + 1).valid);
  }
  std::puts("SUBDIV_CCG_LAYOUT_S300_PASS");
}
