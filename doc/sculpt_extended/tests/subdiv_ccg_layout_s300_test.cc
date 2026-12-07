/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "subdiv_ccg_layout_s300.hh"
#include "subdiv_ccg_eval_schedule_t11.hh"

#include <cassert>
#include <cstdio>
#include <limits>
#include <initializer_list>

using blender::bke::subdiv_ccg_s300::checked_layout;
using blender::bke::subdiv_ccg_s300::topology_counts;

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
  constexpr auto ordinary = topology_counts(4, 3);
  static_assert(ordinary.vertices == 36 && ordinary.edges == 48 &&
                ordinary.faces == 16 && ordinary.loops == 64);
  constexpr auto s300 = topology_counts(18028, 129);
  static_assert(s300.vertices == 300003948);
  static_assert(s300.faces == 295370752);
  static_assert(s300.loops == 1181483008);
  static_assert(s300.loops - 2 * s300.faces == 590741504);
  /* A representable CCG whose edge and loop counts overflow signed int. */
  constexpr auto large = topology_counts(max / (129 * 129), 129);
  static_assert(large.vertices <= max && large.edges > max && large.loops > max);
  static_assert(large.loops - 2 * large.faces > max);
  static_assert(large.edges == int64_t(max / (129 * 129)) * 2 * 129 * 128);
  static_assert(topology_counts(0, 129).loops == 0);
  static_assert(topology_counts(-1, 129).vertices == 0);
  static_assert(topology_counts(max, 129).vertices == 0);
  static_assert(topology_counts(1, max).vertices == 0);
  static_assert(topology_counts(1, 4).vertices == 0);
  using blender::bke::subdiv_ccg_t11::forced_face_batch;
  using blender::bke::subdiv_ccg_t11::regional_batch_scratch_fit;
  static_assert(forced_face_batch(nullptr) == 0);
  static_assert(forced_face_batch("") == 0);
  static_assert(forced_face_batch("0") == 0);
  static_assert(forced_face_batch("16") == 16);
  static_assert(forced_face_batch("32") == 32);
  static_assert(forced_face_batch("999999999999999999999999") == 32);
  static_assert(forced_face_batch("32junk") == 0);
  static_assert(forced_face_batch("-4") == 0);
  static_assert(regional_batch_scratch_fit(4, 81, 52, 16) == 32);
  static_assert(regional_batch_scratch_fit(4, 4225, 52, 16) == 1);
  static_assert(regional_batch_scratch_fit(4, 16641, 52, 16) == 0);
  static_assert(regional_batch_scratch_fit(4, 4225, 52, 64) == 0);
  static_assert(regional_batch_scratch_fit(max, max, max, max) == 0);
  static_assert(regional_batch_scratch_fit(0, 81, 52, 16) == 0);
  for (int area : {4, 81, 289, 1089, 4225, 16641}) {
    for (int workers : {1, 16, 32, 64, 128}) {
      const int64_t budget = std::min<int64_t>(1024 * 1024, (32 * 1024 * 1024) / workers);
      const int fit = regional_batch_scratch_fit(4, area, 52, workers);
      assert(fit == std::min<int64_t>(32, budget / (4LL * area * 52)));
    }
  }
  std::puts("SUBDIV_CCG_LAYOUT_S300_PASS");
}
