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
  SymmetrySupportPlan support;
  // Include uncorrected High, duplicates, the opposite half and a self-pair.
  const std::vector<ResidualKey> high_support{{101,11},{101,12},{202,19},{303,10}};
  const std::vector<ResidualKey> support_expected{{101,11},{101,12},{202,19},{202,28},{303,10}};
  assert(plan_symmetry_support(high_support,4,5,mirror,support));
  assert(support.keys==support_expected && support.boundary_keys==0);
  assert(!plan_symmetry_support(high_support,4,4,mirror,support));
  assert(support.keys==support_expected);
  assert(!plan_symmetry_support({{101,81}},4,5,mirror,support));
  assert(!plan_symmetry_support({{404,11}},4,5,mirror,support));
  assert(!plan_symmetry_support(high_support,0,5,mirror,support));
  assert(support.keys==support_expected);
  assert(plan_symmetry_support({{101,2}},4,2,mirror,support));
  assert(support.keys.size()==2 && support.boundary_keys==2);
  assert(plan_symmetry_support({},4,2,mirror,support) && support.keys.empty());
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
  // SEP09: one address census across the source and both children.
  int source_page=1, first_page=2, second_page=3;
  SeparateOwnedPages pages;
  assert(pages.add(nullptr) && pages.add(nullptr) && pages.size()==0);
  assert(pages.add(&source_page) && pages.add(&first_page) && pages.add(&second_page));
  assert(pages.size()==3 && !pages.add(&source_page) && !pages.add(&first_page));
  assert(pages.size()==3);

  // Provenance is registered at allocation, not inferred from aliases.
  // Counters stand in for raw release callbacks; a protected source page
  // and a transferred candidate must never be released by the journal.
  int protected_page=0, owned_a=0, owned_b=0, transferred=0, unknown=0;
  SeparateOwnedPages protected_pages;
  assert(protected_pages.add(&protected_page));
  auto release=[](void *p) noexcept { ++*static_cast<int *>(p); };
  {
    SeparateAllocationLedger ledger;
    assert(!ledger.track_fresh(nullptr,release,protected_pages));
    assert(!ledger.track_fresh(&protected_page,release,protected_pages));
    assert(!ledger.track_fresh(&unknown,nullptr,protected_pages));
    assert(ledger.track_fresh(&owned_a,release,protected_pages));
    assert(!ledger.track_fresh(&owned_a,release,protected_pages));
    assert(ledger.track_fresh(&owned_b,release,protected_pages));
    assert(ledger.track_fresh(&transferred,release,protected_pages));
    assert(ledger.size()==3);
    assert(!ledger.dispose(&protected_page) && !ledger.dispose(&unknown));
    assert(ledger.transfer(&transferred) && !ledger.transfer(&transferred));
    assert(!ledger.dispose(&transferred));
    assert(ledger.dispose(&owned_a) && !ledger.dispose(&owned_a));
    assert(owned_a==1 && ledger.size()==1);
  }
  assert(owned_b==1 && protected_page==0 && transferred==0 && unknown==0);

  // Construction handoff is allocation-free and does not release raw pages.
  int handed_a=0, handed_b=0;
  {
    SeparateAllocationLedger ledger;
    assert(ledger.track_fresh(&handed_a,release,protected_pages));
    assert(ledger.track_fresh(&handed_b,release,protected_pages));
    assert(ledger.contains(&handed_a) && ledger.contains(&handed_b));
    ledger.release_all_to_owner();
    assert(ledger.size()==0 && !ledger.contains(&handed_a));
  }
  assert(handed_a==0 && handed_b==0);
  release(&handed_a);
  release(&handed_b);
  assert(handed_a==1 && handed_b==1);

  // Pair-wide ownership: retire an old directory, retain the moved page,
  // roll back a new solver lane, and reject a sibling alias and an orphan.
  int old_directory=0, new_directory=0, moved_page=0, sibling_page=0, solver_lane=0, orphan=0;
  {
    SeparateAllocationLedger ledger;
    assert(ledger.track_fresh(&old_directory,release,protected_pages));
    assert(ledger.track_fresh(&moved_page,release,protected_pages));
    assert(ledger.track_fresh(&sibling_page,release,protected_pages));
    assert(ledger.track_fresh(&new_directory,release,protected_pages));
    assert(ledger.dispose(&old_directory) && old_directory==1);
    assert(ledger.contains(&moved_page) && ledger.contains(&new_directory));
    assert(!ledger.track_fresh(&moved_page,release,protected_pages));
    assert(ledger.track_fresh(&solver_lane,release,protected_pages));
    assert(ledger.dispose(&solver_lane) && solver_lane==1);
    SeparateOwnedPages graph;
    assert(graph.add(&moved_page) && graph.add(&new_directory) && graph.add(&sibling_page));
    assert(!graph.add(&moved_page) && graph.size()==ledger.size());
    assert(ledger.track_fresh(&orphan,release,protected_pages));
    assert(graph.size()!=ledger.size()); // unattached allocation on interruption
    // Descriptor traversal is not a destruction authority.
  }
  assert(old_directory==1 && new_directory==1 && moved_page==1 &&
         sibling_page==1 && solver_lane==1 && orphan==1 && protected_page==0);

  // Mirror the exact DNA owning fields; settings and linked owner identity
  // are sentinels. A double exchange restores every field, not just High.
  struct List { void *first; void *last; };
  struct Owner {
    int modifier, totlvl;
    void *sculpt_displacement_texture, *sculpt_shrinkwrap_target;
    List sculpt_layers;
    int sculpt_layer_active, sculpt_layer_recording, sculpt_layer_uid_high_water;
    void *sculpt_color_grids;
    int sculpt_color_grids_num, sculpt_color_level;
    char sculpt_color_attribute[68];
    List sculpt_color_attributes;
    void *sculpt_face_set_grids;
    int sculpt_face_set_grids_num, sculpt_face_set_level;
    int *sculpt_corner_ids;
    int sculpt_corner_ids_num;
  };
  Owner a{1,4,&source_page,&first_page,{&source_page,&first_page},1,1,7,
          &source_page,3,4,"Paint A",{&first_page,&source_page},&first_page,3,4,&source_page,3};
  Owner b{2,4,&second_page,&source_page,{&second_page,&second_page},0,0,9,
          &second_page,2,3,"Paint B",{nullptr,nullptr},&second_page,2,3,&second_page,2};
  const Owner old_a=a, old_b=b;
  const auto same_payload=[](const Owner &x,const Owner &y) {
    return x.sculpt_layers.first==y.sculpt_layers.first &&
           x.sculpt_layers.last==y.sculpt_layers.last &&
           x.sculpt_layer_active==y.sculpt_layer_active &&
           x.sculpt_layer_recording==y.sculpt_layer_recording &&
           x.sculpt_layer_uid_high_water==y.sculpt_layer_uid_high_water &&
           x.sculpt_color_grids==y.sculpt_color_grids &&
           x.sculpt_color_grids_num==y.sculpt_color_grids_num &&
           x.sculpt_color_level==y.sculpt_color_level &&
           std::equal(x.sculpt_color_attribute,x.sculpt_color_attribute+68,y.sculpt_color_attribute) &&
           x.sculpt_color_attributes.first==y.sculpt_color_attributes.first &&
           x.sculpt_color_attributes.last==y.sculpt_color_attributes.last &&
           x.sculpt_face_set_grids==y.sculpt_face_set_grids &&
           x.sculpt_face_set_grids_num==y.sculpt_face_set_grids_num &&
           x.sculpt_face_set_level==y.sculpt_face_set_level &&
           x.sculpt_corner_ids==y.sculpt_corner_ids &&
           x.sculpt_corner_ids_num==y.sculpt_corner_ids_num;
  };
  const auto same_settings=[](const Owner &x,const Owner &y) {
    return x.modifier==y.modifier && x.totlvl==y.totlvl &&
           x.sculpt_displacement_texture==y.sculpt_displacement_texture &&
           x.sculpt_shrinkwrap_target==y.sculpt_shrinkwrap_target;
  };
  static_assert(noexcept(exchange_separate_companion_payload(a,b)));
  exchange_separate_companion_payload(a,b);
  assert(same_payload(a,old_b) && same_payload(b,old_a));
  assert(same_settings(a,old_a) && same_settings(b,old_b));
  exchange_separate_companion_payload(a,b);
  assert(same_payload(a,old_a) && same_payload(b,old_b));
  assert(same_settings(a,old_a) && same_settings(b,old_b));
  Owner borrowed = old_a;
  forget_borrowed_separate_companions(borrowed);
  assert(same_settings(borrowed,old_a));
  assert(borrowed.sculpt_layers.first==nullptr && borrowed.sculpt_layers.last==nullptr &&
         borrowed.sculpt_color_grids==nullptr && borrowed.sculpt_color_attributes.first==nullptr &&
         borrowed.sculpt_color_attributes.last==nullptr && borrowed.sculpt_face_set_grids==nullptr &&
         borrowed.sculpt_corner_ids==nullptr && borrowed.sculpt_corner_ids_num==0 &&
         borrowed.sculpt_layer_uid_high_water==0 && borrowed.sculpt_layer_recording==0 &&
         borrowed.sculpt_color_grids_num==0 && borrowed.sculpt_color_level==0 &&
         borrowed.sculpt_face_set_grids_num==0 && borrowed.sculpt_face_set_level==0 &&
         borrowed.sculpt_layer_active==0);
  assert(std::all_of(borrowed.sculpt_color_attribute,borrowed.sculpt_color_attribute+68,
                     [](char c){return c==0;}));
  assert(same_payload(a,old_a) && same_payload(b,old_b));

  // Two staged owners must remain alive together. A failed final witness
  // restores both live owners AND both private owners.
  Owner pa=old_b,pb=old_a;
  const Owner old_pa=pa, old_pb=pb;
  int visits=0;
  assert(!try_exchange_separate_pair(a,b,pa,pb,[&]() noexcept {
    ++visits;
    assert(same_payload(a,old_pa) && same_payload(b,old_pb));
    assert(same_payload(pa,old_a) && same_payload(pb,old_b));
    return false;
  }));
  assert(visits==1 && same_payload(a,old_a) && same_payload(b,old_b));
  assert(same_payload(pa,old_pa) && same_payload(pb,old_pb));
  assert(!try_exchange_separate_pair(a,b,a,pb,[&]() noexcept {++visits;return true;}));
  assert(!try_exchange_separate_pair(a,b,pa,pa,[&]() noexcept {++visits;return true;}));
  pb.totlvl=3;
  assert(!try_exchange_separate_pair(a,b,pa,pb,[&]() noexcept {++visits;return true;}));
  pb.totlvl=4;
  assert(visits==1 && same_payload(a,old_a) && same_payload(b,old_b));
  assert(try_exchange_separate_pair(a,b,pa,pb,[&]() noexcept {++visits;return true;}));
  assert(visits==2 && same_payload(a,old_pa) && same_payload(b,old_pb));
  assert(same_payload(pa,old_a) && same_payload(pb,old_b));
  assert(same_settings(a,old_a) && same_settings(b,old_b));
  assert(same_settings(pa,old_pa) && same_settings(pb,old_pb));
  std::cout << "SEPARATE_PAIR_ROLLBACK PASS\n";
  std::cout << "SEPARATE_PAIR_OWNERSHIP_EXCHANGE PASS\n";
  std::cout << "SEPARATE_CARRY_WITNESSES PASS\n";
  std::cout << "SEPARATE_CORRECTION_PLAN PASS\n";
  std::cout << "SYMMETRY_CORRECTION_PLAN PASS\n";
}
