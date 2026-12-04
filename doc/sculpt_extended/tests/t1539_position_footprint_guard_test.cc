/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_position_footprint_guard.hh"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
int main()
{
  using F=FootprintMerge;
  auto decide=[](int64_t g,int64_t s,int64_t n,bool invalid=false) {
    return position_footprint_merge(4,100,25,g,s,n,invalid);
  };
  check(decide(0,0,0)==F::Initialize);
  check(decide(4,100,0)==F::Append);
  check(decide(4,100,2)==F::Append);
  check(decide(0,100,0)==F::Initialize);
  check(decide(4,0,0)==F::Initialize);
  check(decide(3,100,0)==F::PreserveInvalid);
  check(decide(4,99,0)==F::PreserveInvalid);
  check(decide(0,100,1)==F::PreserveInvalid);
  check(decide(4,0,1)==F::PreserveInvalid);
  check(decide(4,100,2,true)==F::PreserveInvalid);
  check(decide(4,100,5)==F::PreserveInvalid);
  check(position_footprint_merge(4,99,25,4,99,0,false)==F::PreserveInvalid);
  check(position_footprint_merge(4,100,0,4,100,0,false)==F::PreserveInvalid);
  check(position_footprint_merge(4,100,25,-1,100,0,false)==F::PreserveInvalid);
  const auto max=std::numeric_limits<int64_t>::max();
  check(position_footprint_merge(max,max,2,0,0,0,false)==F::PreserveInvalid);
  std::puts("T1539_POSITION_FOOTPRINT_GUARD_PASS cases=15");
}
