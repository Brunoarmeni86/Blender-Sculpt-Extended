/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "voxel_remesh_budget_candidate.hh"
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>
using namespace blender::bke::ang03_research;
void check(bool b) { if (!b) std::abort(); }
int main()
{
  // Source coefficients from Angelo's macOS model, for test only.
  const Calibration c{Bytes(256)<<20,520,200,160+1250,0};
  auto a=estimate(24.0L,0.125L,12,false,c);
  auto b=estimate(24.0L,0.125L,12,true,c);
  check(a && a->vertices==1536 && b && b->vertices==3072);
  check(a->peak==(Bytes(256)<<20)+1536*1930+2400);
  check(!estimate(24,0,12,false,c));
  check(!estimate(24,std::numeric_limits<long double>::infinity(),12,false,c));
  check(!estimate(std::numeric_limits<long double>::quiet_NaN(),1,12,false,c));
  check(!estimate(24,1e-20L,12,false,c));
  check(!estimate(24,1,UINT64_MAX,false,c));
  // Exact byte boundaries, even when floating point cannot distinguish adjacent integers.
  constexpr Bytes M=UINT64_MAX;
  auto full=estimate(1,1,1,false,{M-1,1,0,0,0});
  check(full && full->peak==M);
  check(!estimate(1,1,1,false,{M,1,0,0,0}));
  check(!estimate(1,1,1,false,{M-1,1,0,0,1}));
  check(!estimate(2,1,1,false,{0,M,0,0,0}));
  check(!estimate(1,1,2,false,{0,1,M,0,0}));
  auto above53=estimate(1,1,1,false,{Bytes(1)<<53,1,0,0,0});
  check(above53 && above53->peak==(Bytes(1)<<53)+1);
  for(Bytes i=1;i<=2000;i++){
    auto exact=estimate(i,1,2,false,{M-i-2,i,1,0,0});
    // vertices=i, per-vertex=i; use a separate simple boundary fixture below.
    check(bool(exact)==(i==1));
    auto edge=estimate(i,1,2,false,{M-i-2,1,1,0,0});
    check(edge && edge->peak==M);
    check(!estimate(i,1,2,false,{M-i-1,1,1,0,0}));
  }
  constexpr Bytes G=Bytes(1)<<30;
  check(ceiling(16*G,8*G,4*G,true)==4*G-(16*G/10+1));
  check(!ceiling(16*G,8*G,{},true));
  check(!ceiling(0,8*G,4*G,true));
  check(ceiling(16*G,8*G,0,true)==0);
  Ledger l;
  { auto t=l.reserve(UINT64_MAX,UINT64_MAX);check(bool(t));
    check(!l.reserve(1,UINT64_MAX));auto u=std::move(t);check(!t&&u.bytes()==UINT64_MAX); }
  check(l.reserved()==0);
  for(Bytes i=1;i<=2000;i++){
    auto t=l.reserve(i,i*2);check(bool(t));
    check(!l.reserve(i+1,i*2));check(!l.reserve(1,i-1));
    {auto u=l.reserve(i,i*2);check(bool(u)&&l.reserved()==i*2);}
    check(l.reserved()==i);
  }
  check(l.reserved()==0);
  for(int round=0;round<40;round++){
    std::barrier gate(33), held(33), release(33);
    std::atomic<int> accepted{0};std::vector<std::thread> threads;
    for(int i=0;i<32;i++)threads.emplace_back([&]{
      gate.arrive_and_wait();auto t=l.reserve(10,100);
      if(t)accepted.fetch_add(1);
      held.arrive_and_wait();release.arrive_and_wait();
    });
    gate.arrive_and_wait();held.arrive_and_wait();
    check(accepted.load()==10&&l.reserved()==100);release.arrive_and_wait();
    for(auto &t:threads)t.join();
    check(l.reserved()==0);
  }
  std::cout<<"PASS 2000 serial budget cases, 1280 concurrent admission attempts, 2000 exact-byte boundary groups, directed checks\n";
}
