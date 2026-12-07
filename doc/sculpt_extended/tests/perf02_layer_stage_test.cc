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
  {
    using blender::bke::multires_layers::implicit_zero_sample_equivalent;
    const Triple zero{0.0f,0.0f,0.0f};
    const Triple finite{1.0f,-2.0f,0.0f};
    assert(implicit_zero_sample_equivalent(zero,finite,finite));
    const auto add_zero = [&](Triple prefix, float strength) {
      for (int axis=0;axis<3;++axis) prefix[axis] += zero[axis] * strength;
      return prefix;
    };
    const Triple negative_zero{-0.0f,1.0f,2.0f};
    assert(!implicit_zero_sample_equivalent(zero,negative_zero,add_zero(negative_zero,1.0f)));
    assert(implicit_zero_sample_equivalent(zero,negative_zero,add_zero(negative_zero,-1.0f)));
    assert(!implicit_zero_sample_equivalent(Triple{-0.0f,0,0},finite,finite));
    assert(!implicit_zero_sample_equivalent(
        Triple{std::numeric_limits<float>::denorm_min(),0,0},finite,finite));
    const Triple nonfinite{std::numeric_limits<float>::infinity(),0,0};
    assert(!implicit_zero_sample_equivalent(zero,nonfinite,nonfinite));
    const Triple nan{std::numeric_limits<float>::quiet_NaN(),0,0};
    assert(!implicit_zero_sample_equivalent(zero,finite,nan));
    /* One incompatible sample prevents omission of the entire grid.
     * Earlier safe samples cannot authorize dropping later nonzero data. */
    bool keep_null = true;
    for (const Triple &d : {zero,zero,Triple{0,0,1.0f},zero}) {
      keep_null = keep_null && implicit_zero_sample_equivalent(d,finite,finite);
    }
    assert(!keep_null);
  }
  {
    using blender::bke::multires_layers::find_adjacent_float_witness;
    const Triple center{1.0f,-2.0f,0.5f};
    const Triple target{std::nextafter(center[0],2.0f),center[1],center[2]};
    const auto exact = [&](const Triple &v) {
      return std::memcmp(v.data(),target.data(),sizeof(Triple)) == 0;
    };
    const auto witness = find_adjacent_float_witness(center,exact);
    assert(witness.found && exact(witness.value) && witness.tested <= 26);
    const auto miss = find_adjacent_float_witness(center,[](const Triple &) { return false; });
    assert(!miss.found && miss.tested == 26);
    const auto same = find_adjacent_float_witness(center,[&](const Triple &v) { return v == center; });
    assert(!same.found && same.tested == 26);
    const auto max = find_adjacent_float_witness(
        Triple{std::numeric_limits<float>::max(),0,0},
        [](const Triple &v) {
          for (float f : v) assert(std::isfinite(f));
          return false;
        });
    assert(!max.found && max.tested == 17);
    const auto invalid = find_adjacent_float_witness(
        Triple{std::numeric_limits<float>::quiet_NaN(),0,0},
        [](const Triple &) { assert(false); return false; });
    assert(!invalid.found && invalid.tested == 0);
    /* Cancellation can make the requested output unrepresentable in the
     * bounded neighborhood. A miss is not permission to change the target. */
    const float base = 16777216.0f;
    const auto impossible = find_adjacent_float_witness(
        Triple{0,0,0},[&](const Triple &v) {
          return base + v[0] == std::nextafter(base, std::numeric_limits<float>::infinity());
        });
    assert(!impossible.found);
  }
  {
    using blender::bke::multires_layers::ExactCandidateChoice;
    ExactCandidateChoice<Triple> choice;
    assert(!choice.offer(Triple{1,2,3}, 1, false));
    assert(!choice.offer(Triple{NAN,0,0}, 2, true));
    assert(!choice.found);
    assert(choice.offer(Triple{4,5,6}, 3, true));
    assert(!choice.offer(Triple{7,8,9}, 4, true));
    assert(choice.found && choice.route == 3 && choice.value == (Triple{4,5,6}));
  }
  {
    using blender::bke::multires_layers::anchored_displacement_candidate;
    using blender::bke::multires_layers::anchored_displacement_candidate_dual;
    using D = std::array<double,3>;
    const D x{1,0,0}, y{0,2,0}, z{0,0,4};
    const Triple old{-0.0f,1,2};
    Triple result{};
    assert(anchored_displacement_candidate(old,D{},x,y,z,1,result));
    assert(std::memcmp(old.data(),result.data(),sizeof(Triple)) == 0);
    assert(anchored_displacement_candidate(old,D{2,4,8},x,y,z,2,result));
    assert(result == (Triple{1,2,3}));
    assert(anchored_displacement_candidate(old,D{2,4,8},x,y,z,-2,result));
    assert(result == (Triple{-1,0,1}));
    const auto previous = result;
    assert(!anchored_displacement_candidate(old,D{1,0,0},x,x,z,1,result));
    assert(result == previous);
    assert(!anchored_displacement_candidate(old,D{1,0,0},x,y,z,0,result));
    assert(!anchored_displacement_candidate(old,D{1e300,0,0},x,y,z,1,result));
    assert(!anchored_displacement_candidate(old,D{NAN,0,0},x,y,z,1,result));
    const D dx{1,0,0},dy{0,0.5,0},dz{0,0,0.25};
    assert(anchored_displacement_candidate_dual(old,D{2,4,8},dx,dy,dz,2,result));
    assert(result == (Triple{1,2,3}));
    assert(anchored_displacement_candidate_dual(old,D{},dx,dy,dz,1,result,true));
    assert(std::memcmp(old.data(),result.data(),sizeof(Triple)) == 0);
    assert(!anchored_displacement_candidate_dual(old,D{1,0,0},D{NAN,0,0},dy,dz,1,result));
    const Triple high{1,2,3};
    assert(anchored_displacement_candidate(high,D{1e-10,0,0},x,y,z,1,result));
    assert(result == high);
    assert(anchored_displacement_candidate(high,D{1e-10,0,0},x,y,z,1,result,true));
    assert(result[0] == std::nextafter(1.0f,2.0f) && result[1] == 2 && result[2] == 3);
    assert(anchored_displacement_candidate(high,D{-1e-10,0,0},x,y,z,1,result,true));
    assert(result[0] == std::nextafter(1.0f,0.0f));
    assert(anchored_displacement_candidate(old,D{},x,y,z,1,result,true));
    assert(std::memcmp(old.data(),result.data(),sizeof(Triple)) == 0);
  }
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
