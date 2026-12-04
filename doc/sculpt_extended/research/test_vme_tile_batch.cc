// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_tile_batch.hh"
#include <cassert>
#include <cstring>
#include <iostream>
using namespace vme;
struct Source{
  Binding id{1,2,3,4,5,6,7,9};U64 calls=0,fail=0,stale=0;
  Binding binding()const{return id;}
  bool evaluate(Sample s,Ptex,Raw &r){
    ++calls;r={{float(s.x)/256.f,float(s.y)/256.f,float(s.grid)},.5f};
    if(calls==stale)++id.payload;
    return calls!=fail;
  }
};
static Vec3 normal(const Vec3 &,const Vec3 &,const Vec3 &,const Vec3 &){return {0,0,1};}
constexpr U64 bytes=1089*sizeof(Surface);
int main(){
  auto l=*Layout::make(4,9,32);
  auto m=*FaceMap::make({4});
  auto t=*StitchTopology::make({{{0,0},{1,1},{2,2},{3,3}}},
                             {{0,{0,1}},{1,{1,2}},{2,{2,3}},{3,{3,0}}});
  auto plan=plan_grid_sweep(l,{0,105,143},{0,125,143},2,2,{8,8});
  assert(plan.status==Status::ok && plan.required.size()==1 && plan.ahead.size()==2);
  assert(plan.required[0].x==3 && plan.ahead[0].x==4 && plan.ahead[1].x==5);
  auto reverse=plan_grid_sweep(l,{0,155,143},{0,135,143},2,2,{8,8});
  assert(reverse.status==Status::ok && reverse.ahead[0].x==3);
  assert(plan_grid_sweep(l,{0,0,0},{1,20,20},2,2,{8,8}).status==Status::invalid);
  assert(plan_grid_sweep(l,{0,0,0},{0,256,256},0,0,{8,8}).status==Status::budget);
  auto corner=plan_grid_sweep(l,{0,252,252},{0,256,256},4,4,{8,8});
  assert(corner.status==Status::ok && corner.required.size()==1 && corner.ahead.empty());
  Source s;auto never=[](){return false;};
  StitchBudget per{8192,24000,bytes};
  BatchBudget budget{32,4*bytes,2,20000};
  TileCache cache(3*bytes,3,s.id);
  auto a=query_tile_batch(cache,l,m,t,plan,s.id,1,per,budget,s,normal,never);
  assert(a.status==Status::ok && a.required.size()==1 && a.prefetched==2 && a.loads==3);
  assert(a.raw_calls==3675 && cache.stats().bytes==3*bytes);
  a.required.clear();
  auto next=plan_grid_sweep(l,{0,129,143},{0,151,143},2,0,{8,8});
  auto b=query_tile_batch(cache,l,m,t,next,s.id,1,per,budget,s,normal,never);
  assert(b.status==Status::ok && b.required.size()==2 && b.raw_calls==0 && b.hits==2);
  assert(cache.stats().evictions==0);
  b.required.clear();
  // Duplicate demand and optional inputs do not duplicate results.
  TilePlan repeated{Status::ok,{{0,3,4},{0,3,4}},{{0,4,4},{0,4,4}}};
  auto d=query_tile_batch(cache,l,m,t,repeated,s.id,1,per,budget,s,normal,never);
  assert(d.status==Status::ok && d.required.size()==1 && d.hits==2 && d.raw_calls==0);
  d.required.clear();
  // With no spare room, prefetch must not evict already resident tiles.
  TileCache pressure(2*bytes,2,s.id);
  auto warm=cached_stitched_tile(pressure,l,m,t,{0,6,4},s.id,1,per,s,normal,never);
  assert(warm.status==Status::ok);warm.lease.reset();
  auto q=query_tile_batch(pressure,l,m,t,plan,s.id,1,per,budget,s,normal,never);
  assert(q.status==Status::ok && q.prefetched==0 && pressure.stats().evictions==0);
  assert(pressure.acquire({s.id,{0,6,4},32,4,1}).status==CacheStatus::hit);
  q.required.clear();
  // All required leases are returned or none; successful clean cache work
  // may survive a later refusal. Budget and count failures are explicit.
  TileCache one(bytes,1,s.id);
  TilePlan two{Status::ok,{{0,3,4},{0,4,4}},{}};
  auto z=query_tile_batch(one,l,m,t,two,s.id,1,per,budget,s,normal,never);
  assert(z.status==Status::budget && z.required.empty() && one.stats().reserved==0);
  auto capped=budget;capped.max_raw_calls=20;
  TileCache cold(bytes,1,s.id);
  z=query_tile_batch(cold,l,m,t,plan,s.id,1,per,capped,s,normal,never);
  assert(z.status==Status::budget && z.raw_calls==20 && z.required.empty() && cold.stats().reserved==0);
  Source fault;fault.stale=5;TileCache fc(3*bytes,3,fault.id);
  z=query_tile_batch(fc,l,m,t,plan,fault.id,1,per,budget,fault,normal,never);
  assert(z.status==Status::stale && z.required.empty() && fc.stats().reserved==0);
  Source cancelled;TileCache cc(3*bytes,3,cancelled.id);
  z=query_tile_batch(cc,l,m,t,plan,cancelled.id,1,per,budget,cancelled,normal,
                     [&](){return cancelled.calls>=10;});
  assert(z.status==Status::cancelled && z.required.empty() && cc.stats().reserved==0);
  std::cout<<"VME_BATCH_PASS cold_raw=3675 predicted_next_raw=0 speculative_evictions=0 native=0\n";
}
