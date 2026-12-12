/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_symmetry_correction_plan.hh"
#include <cassert>
#include <iostream>

using namespace blender::bke::multires_layer_residual;
int main()
{
  // L4 side 9: sample 11 (x=2,y=1) transposes to 19.
  const AxisRecord axis{7, 101, 4, 11, {0,0,0}, 0x33800000u};
  const Record low{7, 101, 4, 11, {0,0,0}, {0x33800000u,0,0}};
  const Record seam{7, 303, 4, 2, {0,0,0}, {0x33800000u,0,0}};
  const CorrectionState prior{{axis},{low,seam}};
  auto mirror = [](int corner) {
    return corner == 101 ? 202 : corner == 202 ? 101 : corner == 303 ? 303 : 0;
  };
  auto valid = [](const auto &row) { return row.expected_high == Bits{0,0,0}; };
  SymmetryCorrectionPlan plan;
  assert(plan_symmetry_corrections(prior, 7, 4, mirror, valid, plan));
  const std::vector<ResidualKey> expected{{101,11},{202,19},{303,2},{303,18}};
  assert(plan.keys == expected && plan.axis_count == 1 && plan.low_count == 2);
  // Neither missing reciprocal mapping nor stale High authorizes a plan.
  assert(!plan_symmetry_corrections(prior, 7, 4, [](int c){return c==101?202:0;}, valid, plan));
  assert(plan.keys == expected);
  assert(!plan_symmetry_corrections(prior, 7, 4, mirror, [](const auto &){return false;}, plan));
  assert(plan.keys == expected && plan.axis_count == 1);
  auto invalid = prior;
  invalid.axis[0].sample = 0;
  assert(!plan_symmetry_corrections(invalid, 7, 4, mirror, valid, plan));
  invalid = prior;
  invalid.low.push_back(seam);
  assert(!plan_symmetry_corrections(invalid, 7, 4, mirror, valid, plan));
  assert(!plan_symmetry_corrections(prior, 8, 4, mirror, valid, plan));
  assert(!plan_symmetry_corrections(prior, 7, 5, mirror, valid, plan));
  assert(plan.keys == expected);
  assert(plan_symmetry_corrections(CorrectionState{}, 7, 4, mirror, valid, plan));
  assert(plan.keys.empty() && plan.axis_count == 0 && plan.low_count == 0);
  std::cout << "SYMMETRY_CORRECTION_PLAN PASS\n";
}
