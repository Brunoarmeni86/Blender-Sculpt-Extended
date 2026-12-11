/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_reconstruction_audit.hh"
#include <cassert>
#include <limits>
#include <array>
using namespace blender::bke::multires_reconstruction_audit;
int main()
{
  int a=1,b=2,c=3;
  assert(protected_repair_pages_disjoint({&a,&b},{&c}));
  assert(!protected_repair_pages_disjoint({&a,&a},{&c}));
  assert(!protected_repair_pages_disjoint({&a,&b},{&c,&a}));
  assert(!protected_repair_pages_disjoint({nullptr,&b},{&c}));
  assert(!protected_repair_pages_disjoint({},{}));
  assert(protected_repair_pages_disjoint({&a},{&b,&b,nullptr}));
  using P=std::array<float,3>;
  P old{0.f,1.f,2.f}, moved{1.f,1.f,2.f}, neg{-0.f,1.f,2.f};
  P bad{std::numeric_limits<float>::quiet_NaN(),1.f,2.f};
  assert(protected_repair_slot_valid(old,old,moved,old,true));
  assert(!protected_repair_slot_valid(old,moved,moved,old,true));
  assert(!protected_repair_slot_valid(old,old,moved,neg,true));
  assert(!protected_repair_slot_valid(old,old,moved,old,false));
  assert(protected_repair_slot_valid(old,old,moved,moved,false));
  assert(!protected_repair_slot_valid(old,old,bad,bad,false));
}
