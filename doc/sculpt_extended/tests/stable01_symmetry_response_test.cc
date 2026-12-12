/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_symmetry_response.hh"
#include <cassert>
#include <iostream>

using namespace blender::bke::multires_corrections::symmetry;
int main()
{
  F3 target{};
  const D3 base{10,20,30}, source{2,4,6}, old{1,2,3}, normal{1,0,0};
  const F3 original{11,22,33};
  assert(mirror_response_target(base,source,old,original,normal,0,false,target));
  assert((target == F3{8,24,36}));
  assert(mirror_response_target(base,source,old,original,normal,.5f,false,target));
  assert((target == F3{9.5f,23,34.5f}));
  assert(mirror_response_target(base,source,old,original,normal,1,false,target));
  assert(exact(target,original));
  assert(mirror_response_target(base,source,old,original,normal,0,true,target));
  assert(exact(target,original));
  assert(!mirror_response_target(base,source,old,F3{0,0,0},normal,0,false,target));
  assert(!mirror_response_target(base,source,old,original,D3{2,0,0},0,false,target));
  assert(!mirror_response_target(base,source,old,original,normal,-1,false,target));
  assert(exact(target,original));

  // Native lanes differ before the final float32 addition, even when
  // the rounded positions are identical. Do not subtract final positions.
  const RawPoint full{{1,2,3},{0x1p-25f,0,0},{1,2,3},{0x1p-28,0,0}};
  const RawPoint muted{{1,2,3},{0,0,0},{1,2,3},{0,0,0}};
  D3 baseline{},response{};
  assert(native_marginal(full,muted,baseline,response));
  assert(response[0]==0x1p-25+0x1p-28 && response[0]!=0);
  assert((baseline==D3{1,2,3}));
  auto stale=full;stale.final[0]=std::nextafter(1.0f,2.0f);
  assert(!native_marginal(stale,muted,baseline,response));
  auto wrong_limit=muted;wrong_limit.limit[0]=2;
  assert(!native_marginal(full,wrong_limit,baseline,response));
  assert(response[0]==0x1p-25+0x1p-28);

  const RawPoint no_active_low{{1,2,3},{0,0,0},{1,2,3},{0,0,0}};
  const std::array<F3,3> columns{{{2,0,0},{0,-4,0},{0,0,1}}};
  F3 low_candidate{};
  assert(propose_interior_low(no_active_low,{1.5f,1,3.25f},columns,low_candidate));
  assert((low_candidate==F3{.25f,.25f,.25f}));
  const auto saved_low=low_candidate;
  assert(!propose_interior_low(no_active_low,{2,2,3},{},low_candidate));
  assert(low_candidate==saved_low);
  assert(propose_interior_low(no_active_low,{1,2,3},columns,low_candidate));
  assert((low_candidate==F3{}));

  F3 high_candidate{};
  assert(propose_interior_high(no_active_low,{1.5f,1,3.25f},
                               {2,-3,4},columns,high_candidate));
  assert((high_candidate==F3{2.25f,-2.75f,4.25f}));
  const auto saved_high=high_candidate;
  assert(!propose_interior_high(no_active_low,{2,2,3},{2,-3,4},{},high_candidate));
  assert(high_candidate==saved_high);

  // Three components of one writer, independently reconstruct full and
  // other-only samples. A second reader is protected and unaffected.
  const std::vector<std::vector<double>> matrix{{2,0,0},{0,-4,0},{0,0,1}};
  const std::vector<double> rhs{.5,-1,.25};
  const std::vector<Witness> witnesses{
      {{1.5f,1.0f,3.25f},{1,2,3},false},
      {{4,5,6},{7,8,9},true}};
  auto reconstruct = [](const std::vector<float> &x, auto &full, auto &other) {
    full = {{float(1.0+2.0*x[0]),float(2.0-4.0*x[1]),float(3.0+x[2])},{4,5,6}};
    other = {{1,2,3},{7,8,9}};
    return true;
  };
  std::vector<float> solved;
  assert(propose_low_verified(matrix,rhs,witnesses,reconstruct,solved));
  assert((solved == std::vector<float>{.25f,.25f,.25f}));
  const auto saved = solved;
  auto bad_protected = [&](const auto &x, auto &full, auto &other) {
    reconstruct(x,full,other);
    full[1][0] = std::nextafter(full[1][0],5.0f);
    return true;
  };
  auto bad_other = [&](const auto &x, auto &full, auto &other) {
    reconstruct(x,full,other);
    other[0][0] = std::nextafter(other[0][0],2.0f);
    return true;
  };
  assert(!propose_low_verified(matrix,rhs,witnesses,bad_protected,solved));
  assert(!propose_low_verified(matrix,rhs,witnesses,bad_other,solved));
  assert(solved == saved);
  auto incomplete = [&](const auto &x, auto &full, auto &other) {
    reconstruct(x,full,other);other.pop_back();return true;
  };
  assert(!propose_low_verified(matrix,rhs,witnesses,incomplete,solved));
  auto zero_witnesses = witnesses;
  zero_witnesses[0].target = {1,2,3};
  assert(propose_low_verified(matrix,{0,0,0},zero_witnesses,reconstruct,solved));
  assert((solved == std::vector<float>{0,0,0}));
  std::cout << "SYMMETRY_RESPONSE PASS\n";
}
