// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_cached_surface.hh"
#include <cassert>
#include <cstring>
#include <future>
#include <functional>
#include <iostream>
#include <thread>
using namespace vme;
struct Source {
  Binding id{1,2,3,4,5,6,7,9};
  U64 calls=0;
  std::function<void(U64)> hook;
  Binding binding()const{return id;}
  bool evaluate(Sample s,Ptex,Raw &r){
    ++calls;
    if(hook)hook(calls);
    r={{float(s.x)/256.f,float(s.y)/256.f,float(s.grid)},.5f};
    return true;
  }
};
static Vec3 normal(const Vec3 &,const Vec3 &,const Vec3 &,const Vec3 &){return {0,0,1};}
int main(){
  auto l=*Layout::make(4,9,32);
  auto m=*FaceMap::make({4});
  auto t=*StitchTopology::make({{{0,0},{1,1},{2,2},{3,3}}},
                             {{0,{0,1}},{1,{1,2}},{2,{2,3}},{3,{3,0}}});
  auto never=[](){return false;};
  constexpr U64 bytes=1089*sizeof(Surface);
  StitchBudget b{8192,24000,bytes};
  Source ref;
  const auto baseline=query_stitched_tile(l,m,t,{0,3,4},ref.id,b,ref,normal,never);
  assert(baseline.status==Status::ok && baseline.scratch_peak_bytes>0);
  b.shared_scratch=std::make_shared<ScratchQuota>(baseline.scratch_peak_bytes);
  auto quota=b.shared_scratch;
  std::promise<void> held,resume;
  auto started=held.get_future(),go=resume.get_future();
  Source a,c;
  a.hook=[&](U64 n){if(n==100){held.set_value();go.wait();}};
  TileCache cache(2*bytes,2,a.id);
  CachedTile first{Status::invalid,false,0,{}};
  std::thread producer([&]{
    first=cached_stitched_tile(cache,l,m,t,{0,3,4},a.id,1,b,a,normal,never);
  });
  assert(started.wait_for(std::chrono::seconds(5))==std::future_status::ready);
  assert(quota->live()>0 && quota->live()<=quota->limit());
  // Identical interior request needs the entire measured peak; the first
  // request is paused with some allocations still held.
  auto denied=cached_stitched_tile(cache,l,m,t,{1,3,4},c.id,1,b,c,normal,never);
  assert(denied.status==Status::budget && !denied.lease);
  assert(cache.stats().reserved==bytes && quota->live()>0);
  resume.set_value();
  producer.join();
  assert(first.status==Status::ok && quota->live()==0);
  assert(first.lease->size()==baseline.values.size());
  assert(std::memcmp(first.lease->data(),baseline.values.data(),bytes)==0);
  auto retry=cached_stitched_tile(cache,l,m,t,{1,3,4},c.id,1,b,c,normal,never);
  assert(retry.status==Status::ok && quota->live()==0 && quota->peak()<=quota->limit());
  // Warm hits require no scratch, even if another allocation fills quota.
  ScratchResource external(quota->limit(),quota);
  auto p=external.allocate(std::size_t(quota->limit()));
  auto hit=cached_stitched_tile(cache,l,m,t,{0,3,4},a.id,1,b,a,normal,never);
  assert(hit.status==Status::ok && hit.hit && hit.raw_calls==0);
  external.deallocate(p,std::size_t(quota->limit()));
  assert(quota->live()==0 && quota->peak()==quota->limit());
  // Concurrent raw PMR allocation stress with independent resources.
  auto stress=std::make_shared<ScratchQuota>(4096);
  std::vector<std::thread> workers;
  for(int i=0;i<8;++i)workers.emplace_back([stress]{
    ScratchResource resource(4096,stress);
    for(int j=0;j<1000;++j){
      try{
        auto *p=resource.allocate(768);
        std::this_thread::yield();
        resource.deallocate(p,768);
      }catch(const ScratchLimit &){}
    }
    assert(resource.live()==0);
  });
  for(auto &w:workers)w.join();
  assert(stress->live()==0 && stress->peak()<=stress->limit());
  std::cout<<"VME_SHARED_SCRATCH_PASS concurrent_workers=8 scratch_peak="<<quota->peak()<<" native=0\n";
}
