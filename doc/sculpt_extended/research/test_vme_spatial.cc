// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_spatial.hh"
#include <cassert>
#include <iostream>
using namespace vme;
struct Source {
  Binding id{1,2,3,4,5,6,7,5};
  U64 calls=0;
  Binding binding()const{return id;}
  bool evaluate(Sample s,Ptex,Raw &r){
    ++calls;
    // Strong local overhang away from the coarse control domain.
    float z=(s.grid==0 && s.x==7 && s.y==7)?100.f:0.f;
    r={{float(s.x)+float(s.grid)*20.f,float(s.y),z},.5f};
    return true;
  }
};
static Vec3 normal(const Vec3 &,const Vec3 &,const Vec3 &,const Vec3 &){return {0,0,1};}
int main(){
  auto l=*Layout::make(4,5,4);
  auto m=*FaceMap::make({4});
  auto t=*StitchTopology::make({{{0,0},{1,1},{2,2},{3,3}}},
                             {{0,{0,1}},{1,{1,2}},{2,{2,3}},{3,{3,0}}});
  Source s;
  bool stop=false;
  auto cancel=[&]{return stop;};
  constexpr U64 bytes=25*sizeof(Surface);
  TileCache cache(2*bytes,2,s.id);
  StitchBudget per{10000,30000,bytes};
  auto load=[&](Tile tile,U64 remaining){
    auto b=per;b.max_raw_calls=std::min(b.max_raw_calls,remaining);
    return cached_stitched_tile(cache,l,m,t,tile,s.id,1,b,s,normal,cancel);
  };
  auto budget=SpatialBudget{64,*SpatialTree::build_bytes(l),1000000};
  auto built=SpatialTree::create(l,s.id,1,budget,s,load,cancel);
  assert(built.status==Status::ok && built.tree && built.tiles_read==64);
  assert(cache.stats().bytes<=2*bytes && cache.stats().reserved==0);
  assert(built.tree->resident_bytes()<budget.max_metadata_bytes);
  auto q=built.tree->query_box(l,s.id,1,{{6,6,99},{8,8,101}},{127,64},s,cancel);
  assert(q.status==Status::ok && q.candidates.size()==1 && same_tile(q.candidates[0],{0,1,1}));
  // Independent exhaustive candidate comparison for 100 deterministic boxes.
  for(int i=0;i<100;++i){
    float x=float((i*37)%85),y=float((i*13)%20);
    Bounds box{{x,y,-1},{x+3,y+3,1}};
    std::vector<Tile> oracle;
    for(U64 g=0;g<l.grids();++g)for(unsigned ty=0;ty<l.axis();++ty)
      for(unsigned tx=0;tx<l.axis();++tx){
        Tile tile{g,tx,ty};
        auto raw=load(tile,10000);
        assert(raw.status==Status::ok);
        auto b=exact_tile_bounds(l,tile,raw.lease);
        assert(b);
        if(b->overlaps(box))oracle.push_back(tile);
      }
    auto actual=built.tree->query_box(l,s.id,1,box,{127,64},s,cancel);
    assert(actual.status==Status::ok && actual.candidates.size()==oracle.size());
    assert(std::equal(actual.candidates.begin(),actual.candidates.end(),oracle.begin(),same_tile));
  }
  // Exact axis-aligned oracle independent of slab arithmetic, including
  // signed zero, tangent intervals, origin inside a bound and reverse rays.
  for(int i=0;i<80;++i){
    const float x=float((i*37)%85),y=float((i*13)%20);
    const bool reverse=i%2==0;
    Ray ray{{x,y,reverse?110.f:-10.f},{-0.f,0.f,reverse?-1.f:1.f},0,120};
    auto actual=built.tree->query_ray(l,s.id,1,ray,{127,64},s,cancel);
    assert(actual.status==Status::ok);
    std::vector<Tile> oracle,actual_tiles;
    for(U64 g=0;g<l.grids();++g)for(unsigned ty=0;ty<l.axis();++ty)
      for(unsigned tx=0;tx<l.axis();++tx){
        Tile tile{g,tx,ty};
        auto raw=load(tile,10000);
        auto b=exact_tile_bounds(l,tile,raw.lease);
        assert(b);
        if(b->lo[0]<=x && x<=b->hi[0] && b->lo[1]<=y && y<=b->hi[1]){
          oracle.push_back(tile);
        }
      }
    for(std::size_t j=0;j<actual.candidates.size();++j){
      const auto &c=actual.candidates[j];
      actual_tiles.push_back(c.tile);
      assert(c.interval.near<=c.interval.far && c.interval.near>=0 && c.interval.far<=120);
      if(j)assert(actual.candidates[j-1].interval.near<=c.interval.near);
    }
    std::sort(actual_tiles.begin(),actual_tiles.end(),[](Tile a,Tile b){return tile_order(a)<tile_order(b);});
    assert(actual_tiles.size()==oracle.size());
    assert(std::equal(actual_tiles.begin(),actual_tiles.end(),oracle.begin(),same_tile));
  }
  const Bounds unit{{0,0,0},{1,1,1}};
  assert(conservative_ray_interval({{-1,1,1},{1,0,0},1,1},unit));
  assert(!conservative_ray_interval({{-1,2,1},{1,0,0},0,5},unit));
  assert(conservative_ray_interval({{.5f,.5f,.5f},{-1,1,0},0,5},unit)->near==0);
  assert(conservative_ray_interval({{2,2,2},{-1,-1,-1},1,1},unit));
  assert(built.tree->query_ray(l,s.id,1,{{0,0,0},{0,0,0},0,1},{127,64},s,cancel).status==Status::invalid);
  assert(built.tree->query_ray(l,s.id,1,{{7,7,110},{0,0,-1},0,120},{1,64},s,cancel).status==Status::budget);
  Bounds all{{-100,-100,-100},{1000,1000,1000}};
  auto full=built.tree->query_box(l,s.id,1,all,{127,64},s,cancel);
  assert(full.status==Status::ok && full.candidates.size()==64);
  assert(built.tree->query_box(l,s.id,1,all,{127,1},s,cancel).candidates.empty());
  assert(built.tree->query_box(l,s.id,1,all,{1,64},s,cancel).status==Status::budget);
  auto small=budget;--small.max_metadata_bytes;
  U64 calls=s.calls;
  assert(SpatialTree::create(l,s.id,1,small,s,load,cancel).status==Status::budget && s.calls==calls);
  auto missing=[&](Tile tile,U64 remaining){
    if(tile.grid==2)return CachedTile{Status::evaluator_refused,false,0,{}};
    return load(tile,remaining);
  };
  auto bad=SpatialTree::create(l,s.id,1,budget,s,missing,cancel);
  assert(bad.status==Status::evaluator_refused && !bad.tree && bad.tiles_read==32);
  stop=true;
  assert(built.tree->query_box(l,s.id,1,all,{127,64},s,cancel).status==Status::cancelled);
  stop=false;++s.id.payload;
  assert(built.tree->query_box(l,s.id,1,all,{127,64},s,cancel).status==Status::stale);
  auto l9=*Layout::make(6144,9,32);
  auto l10=*Layout::make(6144,10,32);
  std::cout<<"VME_SPATIAL_PASS tiles=64 reference_queries=100 L9_metadata_build_bytes="
           <<*SpatialTree::build_bytes(l9)<<" L10_metadata_build_bytes="
           <<*SpatialTree::build_bytes(l10)<<" native=0\n";
}
