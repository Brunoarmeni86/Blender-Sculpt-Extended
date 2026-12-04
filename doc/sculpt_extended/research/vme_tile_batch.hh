// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* Research VME03-C2: bounded coherent read batch and grid-local speculative
 * plan. Not a brush footprint oracle, PBVH, async scheduler or master writer.
 * Required tiles must be conservatively supplied by the actual brush/picking
 * footprint, including cross-grid dependencies. Immutable source required. */
#include "vme_cached_surface.hh"
#include <tuple>

namespace vme {
inline bool same_tile(Tile a,Tile b){return a.grid==b.grid && a.x==b.x && a.y==b.y;}
inline auto tile_order(Tile a){return std::make_tuple(a.grid,a.y,a.x);}
struct TilePlan {Status status;std::vector<Tile> required,ahead;};
struct GridPoint {U64 grid;unsigned x,y;};
struct PlanBudget {U64 max_required,max_ahead;};
inline TilePlan plan_grid_sweep(const Layout &l,GridPoint from,GridPoint to,
                                unsigned radius,unsigned prediction_steps,PlanBudget budget)
{
  if(from.grid!=to.grid || !l.valid({from.grid,from.x,from.y}) ||
     !l.valid({to.grid,to.x,to.y}) || radius>l.cells() || prediction_steps>4)
    return {Status::invalid,{},{}};
  // Conservative axis-aligned rectangle in this ONE grid's sample domain.
  // Does not convert world-space brush radius or cross coarse seams.
  using I=std::int64_t;
  const auto clamp=[&](I x){return unsigned(std::max(I(0),std::min(I(l.cells()),x)));};
  auto rect=[&](I ax,I ay,I bx,I by){
    auto a=*l.owner({from.grid,clamp(std::min(ax,bx)-radius),clamp(std::min(ay,by)-radius)});
    auto b=*l.owner({from.grid,clamp(std::max(ax,bx)+radius),clamp(std::max(ay,by)+radius)});
    return Rect{a.x,a.y,b.x,b.y};
  };
  auto r=rect(from.x,from.y,to.x,to.y);
  U64 n;
  if(!mul(r.x1-r.x0+1,r.y1-r.y0+1,n) || n>budget.max_required ||
     n>std::vector<Tile>().max_size())return {Status::budget,{},{}};
  try{
    TilePlan out{Status::ok,{},{}};
    out.required.reserve(std::size_t(n));
    for(unsigned y=r.y0;y<=r.y1;++y)
      for(unsigned x=r.x0;x<=r.x1;++x)out.required.push_back({from.grid,x,y});
    if(!prediction_steps || !budget.max_ahead)return out;
    I px=I(to.x)+(I(to.x)-I(from.x))*prediction_steps;
    I py=I(to.y)+(I(to.y)-I(from.y))*prediction_steps;
    auto q=rect(to.x,to.y,clamp(px),clamp(py));
    // Enumerate in direction of motion, bounded by the grid's tile axis.
    // Nearest-to-current priority along the predicted rectangle, not a ray.
    bool revx=px<I(to.x),revy=py<I(to.y);
    for(unsigned iy=0;iy<=q.y1-q.y0;++iy){
      unsigned y=revy?q.y1-iy:q.y0+iy;
      for(unsigned ix=0;ix<=q.x1-q.x0;++ix){
        unsigned x=revx?q.x1-ix:q.x0+ix;
        if(x>=r.x0 && x<=r.x1 && y>=r.y0 && y<=r.y1)continue;
        out.ahead.push_back({from.grid,x,y});
        if(out.ahead.size()>=budget.max_ahead)return out;
      }
    }
    return out;
  }catch(const std::bad_alloc &){return {Status::allocation_failed,{},{}};}
   catch(const std::length_error &){return {Status::allocation_failed,{},{}};}
}
struct BatchBudget {U64 max_requests,max_required_bytes,max_ahead_loads,max_raw_calls;};
struct BatchTile {Tile tile;TileLease lease;};
struct BatchResult {
  Status status; U64 hits=0,loads=0,raw_calls=0,prefetched=0;
  std::vector<BatchTile> required;
};
/* Required results all-or-none; successfully cached clean tiles may remain
 * after failure. Required leases held until final validation. Prefetch has
 * no right to evict, and failure due to pressure is optional. No prefetch
 * across an obsolete epoch. Total raw calls bounded including speculative.
 * External source lease is necessary across final return and consumption. */
template<class Source,class QuadNormal,class Cancel>
BatchResult query_tile_batch(TileCache &cache,const Layout &l,const FaceMap &map,
                             const StitchTopology &topo,const TilePlan &plan,
                             Binding expected,U64 policy,StitchBudget per_tile,
                             BatchBudget budget,Source &source,QuadNormal normal,Cancel cancelled)
{
  BatchResult out{Status::ok,0,0,0,0,{}};
  auto fail=[&](Status s){out.status=s;out.required.clear();return std::move(out);};
  if(plan.status!=Status::ok)return fail(plan.status);
  U64 requests;
  if(!add(plan.required.size(),plan.ahead.size(),requests) || requests>budget.max_requests)
    return fail(Status::budget);
  if(!expected.valid() || expected.level!=l.level() || !policy ||
     map.grids()!=l.grids() || topo.grids()!=l.grids())return fail(Status::invalid);
  auto live=[&](){
    if(cancelled())return Status::cancelled;
    if(!(source.binding()==expected) || !cache.admits(expected))return Status::stale;
    return Status::ok;
  };
  try{
    if(auto s=live();s!=Status::ok)return fail(s);
    // Deduplicate required keys in canonical order, preserving optional priority.
    auto required=plan.required;
    std::sort(required.begin(),required.end(),[](Tile a,Tile b){return tile_order(a)<tile_order(b);});
    required.erase(std::unique(required.begin(),required.end(),same_tile),required.end());
    U64 bytes=0;
    for(auto tile:required){
      auto r=l.rect(tile);U64 count,size,next;
      if(!r)return fail(Status::invalid);
      if(!mul(r->x1-r->x0+1,r->y1-r->y0+1,count) ||
         !mul(count,sizeof(Surface),size) || !add(bytes,size,next) ||
         next>budget.max_required_bytes)return fail(Status::budget);
      bytes=next;
    }
    for(auto tile:plan.ahead)if(!l.rect(tile))return fail(Status::invalid);
    out.required.reserve(required.size());
    auto request=[&](Tile tile,bool demand){
      auto b=per_tile;
      b.max_raw_calls=std::min(b.max_raw_calls,budget.max_raw_calls-out.raw_calls);
      auto r=cached_stitched_tile(cache,l,map,topo,tile,expected,policy,b,source,normal,cancelled,demand);
      out.raw_calls+=r.raw_calls;
      if(r.status==Status::ok){if(r.hit)++out.hits;else ++out.loads;}
      return r;
    };
    for(auto tile:required){
      if(auto s=live();s!=Status::ok)return fail(s);
      auto r=request(tile,true);
      if(r.status!=Status::ok)return fail(r.status);
      out.required.push_back({tile,std::move(r.lease)});
    }
    std::vector<Tile> seen=required;
    seen.reserve(std::size_t(requests));
    for(auto tile:plan.ahead){
      if(out.prefetched>=budget.max_ahead_loads || out.raw_calls==budget.max_raw_calls)break;
      if(std::any_of(seen.begin(),seen.end(),[&](Tile s){return same_tile(s,tile);}))continue;
      seen.push_back(tile);
      if(auto s=live();s!=Status::ok)return fail(s);
      auto r=request(tile,false);
      if(r.status==Status::budget || r.status==Status::evaluator_refused ||
         r.status==Status::allocation_failed)break;
      if(r.status!=Status::ok)return fail(r.status);
      if(!r.hit)++out.prefetched;
    }
    if(auto s=live();s!=Status::ok)return fail(s);
    return out;
  }catch(const std::bad_alloc &){return fail(Status::allocation_failed);}
   catch(const std::length_error &){return fail(Status::allocation_failed);}
}
} // namespace vme
