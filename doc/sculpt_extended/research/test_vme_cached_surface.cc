// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_cached_surface.hh"
#include "vme_bake_sample.hh"
#include <cassert>
#include <cstring>
#include <iostream>
using namespace vme;
struct Source {
  Binding id{1,2,3,4,5,6,7,9};U64 calls=0,fail=0;
  Binding binding()const{return id;}
  bool evaluate(Sample s,Ptex,Raw &r){
    ++calls;r={{float(s.x)/256.f,float(s.y)/256.f,float(s.grid)},.5f};
    return calls!=fail;
  }
};
static Vec3 normal(const Vec3 &,const Vec3 &,const Vec3 &,const Vec3 &){return {0,0,1};}
static bool same(const Surface &a,const Surface &b){
  return std::memcmp(&a,&b,sizeof(Surface))==0;
}
int main(){
  auto l=*Layout::make(4,9,32);
  auto m=*FaceMap::make({4});
  auto t=*StitchTopology::make({{{0,0},{1,1},{2,2},{3,3}}},
                             {{0,{0,1}},{1,{1,2}},{2,{2,3}},{3,{3,0}}});
  Source s;auto never=[](){return false;};
  constexpr U64 bytes=1089*sizeof(Surface);
  StitchBudget b{8192,24000,bytes};
  TileCache cache(4*bytes,4,s.id);
  Tile tile{0,3,4};
  auto a=cached_stitched_tile(cache,l,m,t,tile,s.id,1,b,s,normal,never);
  assert(a.status==Status::ok && !a.hit && a.raw_calls==1225);
  auto q=cached_stitched_tile(cache,l,m,t,tile,s.id,1,b,s,normal,never);
  assert(q.status==Status::ok && q.hit && q.raw_calls==0 && q.lease==a.lease);
  const U64 initial=s.calls;
  CachedSurfaceReader<Source,decltype(&normal),decltype(never)> reader(
      cache,l,m,t,s.id,1,b,s,normal,never);
  for(unsigned i=0;i<1000;++i){
    Surface v{};
    assert(reader.read({0,100+i%20,135+i%20},v));
    assert(same(v,(*a.lease)[(135+i%20-128)*33+100+i%20-96]));
  }
  assert(s.calls==initial && reader.hits==1000 && reader.loads==0);
  a.lease.reset();q.lease.reset();
  // Same evaluator/cache serves the baker; four samples across a tile corner.
  auto texel=bake_sample(l,0,127.75f/256.f,159.75f/256.f,s.id,reader,never);
  assert(texel.status==Status::ok && texel.surface && reader.loads==3);
  assert(texel.surface->position[0]==127.75f/256.f);
  assert(texel.surface->position[1]==159.75f/256.f);
  U64 warm=s.calls;
  for(unsigned i=0;i<100;++i){
    auto r=bake_sample(l,0,127.75f/256.f,159.75f/256.f,s.id,reader,never);
    assert(r.status==Status::ok && same(*r.surface,*texel.surface));
  }
  assert(s.calls==warm);
  assert(cache.stats().bytes==4*bytes && cache.stats().reserved==0);
  // Failure must abandon reservation, so retry succeeds.
  Source f;TileCache fail(bytes,1,f.id);f.fail=3;
  auto bad=cached_stitched_tile(fail,l,m,t,tile,f.id,1,b,f,normal,never);
  assert(bad.status==Status::evaluator_refused && !bad.lease && fail.stats().reserved==0);
  f.fail=0;
  auto good=cached_stitched_tile(fail,l,m,t,tile,f.id,1,b,f,normal,never);
  assert(good.status==Status::ok);
  auto blocked=cached_stitched_tile(fail,l,m,t,{0,4,4},f.id,1,b,f,normal,never);
  assert(blocked.status==Status::budget && !blocked.lease);
  ++f.id.payload;assert(fail.advance(f.id,2));
  auto stale=cached_stitched_tile(fail,l,m,t,tile,reader.binding(),1,b,f,normal,never);
  assert(stale.status==Status::stale && !stale.lease);
  std::cout<<"VME_SHARED_PROVIDER_PASS warm_stroke_reads=1000 warm_bake_samples=100 raw_calls_saved=reference_only native=0\n";
}
