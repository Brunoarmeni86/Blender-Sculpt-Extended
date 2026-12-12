/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_symmetry_correction_plan.hh"
#include "BKE_multires_separate_correction_plan.hh"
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
  SeparateCorrectionPlan split;
  auto unchanged = [](bool first, const auto &row) {
    return first && row.corner_id == 101;
  };
  assert(plan_separate_corrections(prior, 7, 4, {303,101,202}, {101}, {303,202},
                                   valid, unchanged, split));
  assert(split.first.axis.size() == 1 && split.first.low.size() == 1);
  assert(split.second.axis.empty() && split.second.low.size() == 1);
  assert(same_axis_record(split.first.axis[0], axis));
  assert(same_record(split.first.low[0], low));
  assert(same_record(split.second.low[0], seam));
  assert(split.first_rebase.empty());
  const std::vector<ResidualKey> seam_rebase{{303,2}};
  assert(split.second_rebase == seam_rebase);
  // A non-correction corner must still be partitioned exactly once.
  assert(!plan_separate_corrections(prior,7,4,{101,202,303},{101},{101,303},
                                    valid,unchanged,split));
  assert(!plan_separate_corrections(prior,7,4,{101,202,303},{101},{202,404},
                                    valid,unchanged,split));
  assert(!plan_separate_corrections(prior,7,4,{101,202,303},{101},{303},
                                    valid,unchanged,split));
  assert(!plan_separate_corrections(prior,7,4,{101,101,303},{101},{202,303},
                                    valid,unchanged,split));
  assert(!plan_separate_corrections(prior,7,4,{101,202,303},{101},{202,303},
                                    [](const auto &){return false;},unchanged,split));
  assert(split.second_rebase == seam_rebase && same_record(split.second.low[0],seam));
  assert(plan_separate_corrections(prior,7,4,{101,202,303},{303},{202,101},
                                    valid,[](bool,const auto &){return false;},split));
  const std::vector<ResidualKey> shared_key{{101,11}};
  assert(split.second_rebase == shared_key); // Axis + Low at same sample.
  assert(split.first_rebase == seam_rebase);
  assert(plan_separate_corrections(CorrectionState{},7,4,{101,202,303},{303},{101,202},
                                    valid,unchanged,split));
  assert(split.first.low.empty() && split.second.axis.empty() && split.first_rebase.empty());
  std::vector<SeparateCarryWitness> witnesses;
  for (int layers=1; layers<=4; ++layers) {
    assert(separate_carry_witnesses(layers,witnesses));
    const size_t states=size_t(2+3*layers);
    assert(witnesses.size()==2*states);
    for (size_t j=0;j<states;++j) {
      const auto &a=witnesses[j], &b=witnesses[j+states];
      assert(!a.plain && b.plain && a.isolated==b.isolated &&
             a.omitted==b.omitted && a.strength==b.strength);
    }
    assert(witnesses[0].isolated==-1 && witnesses[0].omitted==-1);
    assert(witnesses[1].isolated==-1 && witnesses[1].omitted==layers);
    for (int k=0;k<layers;++k) {
      assert(witnesses[2+3*k].omitted==k && witnesses[2+3*k].isolated==-1);
      assert(witnesses[3+3*k].isolated==k && witnesses[3+3*k].strength==1.0f);
      assert(witnesses[4+3*k].isolated==k && witnesses[4+3*k].strength==-1.0f);
    }
  }
  assert(!separate_carry_witnesses(0,witnesses) && witnesses.size()==28);
  assert(!separate_carry_witnesses(5,witnesses) && witnesses.size()==28);
  std::cout << "SEPARATE_CARRY_WITNESSES PASS\n";
  std::cout << "SEPARATE_CORRECTION_PLAN PASS\n";
  std::cout << "SYMMETRY_CORRECTION_PLAN PASS\n";
}
