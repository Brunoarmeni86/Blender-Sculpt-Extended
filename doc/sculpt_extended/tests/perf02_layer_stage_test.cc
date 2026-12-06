/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_layer_stage.hh"
#include "BKE_multires_transaction.hh"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>

using blender::bke::multires_layers::exact_stage_slice_valid;
using blender::bke::multires_layers::exact_stage_slice_store;
using blender::bke::multires_transaction::Plan;
using Triple = std::array<float, 3>;

int main()
{
  constexpr int area = 4;
  const auto selected = [](int i) { return i == 1 || i == 3; };
  const auto all = [](int) { return true; };
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const std::array<Triple, 6> stage = {{{99, 99, 99}, {1, 2, 3}, {4, -0.0f, 6},
                                       {nan, nan, nan}, {7, 8, 9}, {10, 11, 12}}};
  const auto value = [&](uint64_t i, int axis) { return stage.at(i).at(axis); };
  assert(exact_stage_slice_valid(area, stage.size(), 1, 2, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 1, 1, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 1, 3, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 5, 2, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 2, 2, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 0, 3, false, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 0, 4, false, all, value));
  const auto dense_selected = [](int i) { return i == 0 || i == 2; };
  assert(exact_stage_slice_valid(area, stage.size(), 2, 4, false, dense_selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), UINT64_MAX, 2, true, selected, value));
  assert(!exact_stage_slice_valid(area, stage.size(), 1, 2, true,
                                  [](int) { return false; }, value));

  std::array<Triple, area> existing = {{{20, 21, 22}, {23, 24, 25},
                                       {26, 27, 28}, {29, 30, 31}}};
  const auto original = existing;
  exact_stage_slice_store(area, 1, true, selected,
                         [&](int dst, uint64_t src) { existing.at(dst) = stage.at(src); });
  assert(existing[0] == original[0] && existing[2] == original[2]);
  assert(existing[1] == stage[1] && existing[3] == stage[2]);
  assert(std::signbit(existing[3][1]));
  std::array<Triple, area> implicit_zero{};
  exact_stage_slice_store(area, 2, false, dense_selected,
                         [&](int dst, uint64_t src) { implicit_zero.at(dst) = stage.at(src); });
  assert(implicit_zero[0] == stage[2] && implicit_zero[2] == stage[4]);
  assert(implicit_zero[1] == Triple{} && implicit_zero[3] == Triple{});

  Plan plan(128);
  assert(plan.reserve(2, sizeof(Triple)));
  assert(plan.reserve(area, sizeof(Triple)));
  assert(plan.seal(true));
  assert(plan.mark_published());
  Plan refused(48);
  assert(refused.reserve(2, sizeof(Triple)));
  assert(!refused.reserve(area, sizeof(Triple)));
  assert(!refused.seal(true));
  assert(!refused.mark_published());
}
