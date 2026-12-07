/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "subdiv_ccg_layout_s300.hh"
#include "subdiv_ccg_eval_schedule_t11.hh"
#include "multires_pbvh_group_probe_v01.hh"

#include <cassert>
#include <cstdio>
#include <limits>
#include <initializer_list>

using blender::bke::subdiv_ccg_s300::checked_layout;
using blender::bke::subdiv_ccg_s300::topology_counts;

int main()
{
  constexpr int max = std::numeric_limits<int>::max();
  using blender::bke::pbvh::group_probe_v01::grid_budget;
  using blender::bke::pbvh::group_probe_v01::nonempty_split;
  static_assert(grid_budget(0) == 0);
  static_assert(grid_budget(max) == 0);
  static_assert(grid_budget(129) == 16);
  static_assert(grid_budget(257) == 4);
  static_assert(grid_budget(513) == 1);
  static_assert(grid_budget(1025) == 1); // Oversized singleton, not hard budget.
  static_assert(nonempty_split(8, 0) == 4);
  static_assert(nonempty_split(9, 9) == 4);
  static_assert(nonempty_split(9, 3) == 3);
  static_assert(nonempty_split(1, 0) == 0);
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
  static_assert(blender::bke::subdiv_ccg_t11::max_regional_tune_entries == 64);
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
  using blender::bke::subdiv_ccg_t11::coincident_limit_index;
  static_assert(coincident_limit_index(-1, 5, 25, 3, 1) == -1);
  static_assert(coincident_limit_index(0, 5, 0, 3, 1) == -1);
  static_assert(coincident_limit_index(12, 5, 24, 3, 1) == -1);
  static_assert(coincident_limit_index(12, 5, 25, 3, 1) == 0);
  static_assert(coincident_limit_index(37, 5, 25, 3, 1) == -1);
  static_assert(coincident_limit_index(37, 5, 25, 3, 2) == 1);
  static_assert(coincident_limit_index(4, 3, 9, 5, 1) == 4);
  static_assert(coincident_limit_index(12, 5, 25, 35, 1) == -1);
  for (int side : {3,5,9,17,33,65,129}) {
    for (int cache_side : {3,5,9,17,33}) {
      int hits = 0;
      std::vector<int> seen(2 * (cache_side-2) * (cache_side-2));
      for (int i = 0; i < 2 * side * side; ++i) {
        const auto index = coincident_limit_index(i, side, side*side, cache_side, 2);
        if (index >= 0) {
          assert(index < int64_t(seen.size()));
          assert(++seen[size_t(index)] == 1);
          ++hits;
        }
      }
      const int inner = std::min(side, cache_side) - 2;
      assert(hits == 2 * inner * inner);
    }
  }
  using blender::bke::subdiv_ccg_t11::TileSpan;
  using blender::bke::subdiv_ccg_t11::append_tile_span;
  using blender::bke::subdiv_ccg_t11::tile_span_at;
  for (const int tile : {1, 3, 8, 17, 100}) {
    std::vector<TileSpan> spans;
    assert(append_tile_span(spans, 2, 5, 100, tile));
    assert(append_tile_span(spans, 7, 9, 100, tile));
    assert(append_tile_span(spans, 24, 21, 100, tile));
    assert(append_tile_span(spans, 99, 1, 100, tile));
    assert(spans.size() == 3);
    assert(!append_tile_span(spans, 99, 1, 100, tile));
    assert(!append_tile_span(spans, 100, 1, 100, tile));
    assert(!append_tile_span(spans, -1, 1, 100, tile));
    int seen[100] = {};
    for (int64_t chunk = 0; chunk < spans.back().end_chunk; ++chunk) {
      int64_t start = -1;
      int count = 0;
      assert(tile_span_at(spans, chunk, tile, start, count));
      assert(count > 0 && count <= tile && start >= 0 && start + count <= 100);
      for (int64_t i = start; i < start + count; ++i) {
        ++seen[i];
      }
    }
    for (int i = 0; i < 100; ++i) {
      assert(seen[i] == int((i >= 2 && i < 16) || (i >= 24 && i < 45) || i == 99));
    }
    int64_t start = 0;
    int count = 0;
    assert(!tile_span_at(spans, spans.back().end_chunk, tile, start, count));
  }
  std::vector<TileSpan> huge;
  assert(append_tile_span(huge, 0, max, max, 1));
  assert(huge.back().end_chunk == max);
  int64_t last = 0;
  int count = 0;
  assert(tile_span_at(huge, max - 1, 1, last, count));
  assert(last == max - 1 && count == 1);
  std::puts("SUBDIV_CCG_LAYOUT_S300_PASS");
}
