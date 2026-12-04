// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME03-C1: synchronous reference bridge between immutable evaluated
 * tiles, the regional evaluator, and arbitrary read-only consumers.
 * Native snapshot/descriptor lease and thread-safe source are caller duties. */
#include "vme_tile_cache.hh"

namespace vme {
struct CachedTile {
  Status status;
  bool hit;
  U64 raw_calls;
  TileLease lease;
};
class ReservationGuard {
  TileCache &cache_;
  const Reservation &r_;
 public:
  ReservationGuard(TileCache &c,const Reservation &r):cache_(c),r_(r){}
  ~ReservationGuard(){cache_.abandon(r_);}
  ReservationGuard(const ReservationGuard &)=delete;
  ReservationGuard &operator=(const ReservationGuard &)=delete;
};
inline Status cache_failure(CacheStatus s){
  switch(s){
    case CacheStatus::budget:return Status::budget;
    case CacheStatus::stale:return Status::stale;
    case CacheStatus::allocation_failed:return Status::allocation_failed;
    case CacheStatus::busy:return Status::evaluator_refused;
    default:return Status::invalid;
  }
}
template<class Source,class QuadNormal,class Cancel>
CachedTile cached_stitched_tile(TileCache &cache,const Layout &l,const FaceMap &map,
                               const StitchTopology &topo,Tile tile,Binding expected,
                               U64 policy,StitchBudget budget,Source &source,
                               QuadNormal normal,Cancel cancelled,bool allow_eviction=true)
{
  if(cancelled())return {Status::cancelled,false,0,{}};
  if(!(source.binding()==expected))return {Status::stale,false,0,{}};
  if(map.grids()!=l.grids() || topo.grids()!=l.grids() || expected.level!=l.level())
    return {Status::invalid,false,0,{}};
  CacheKey key{expected,tile,l.tile_cells(),l.grids(),policy};
  auto a=cache.acquire(key,allow_eviction);
  if(a.status==CacheStatus::hit){
    if(cancelled())return {Status::cancelled,true,0,{}};
    if(!(source.binding()==expected) || !cache.admits(expected))return {Status::stale,true,0,{}};
    return {Status::ok,true,0,std::move(a.lease)};
  }
  if(a.status!=CacheStatus::reserved || !a.ticket)
    return {cache_failure(a.status),false,0,{}};
  ReservationGuard guard(cache,*a.ticket);
  auto r=query_stitched_tile(l,map,topo,tile,expected,budget,source,normal,cancelled);
  if(r.status!=Status::ok)return {r.status,false,r.raw_calls,{}};
  if(cancelled())return {Status::cancelled,false,r.raw_calls,{}};
  auto observed=source.binding();
  auto p=cache.publish(*a.ticket,observed,std::move(r.values));
  if(p.status!=CacheStatus::published)return {cache_failure(p.status),false,r.raw_calls,{}};
  return {Status::ok,false,r.raw_calls,std::move(p.lease)};
}
// Copy one sample out of a pinned tile. No borrowed pointer escapes.
// Per-sample lookup is a reference implementation, not optimized baking.
template<class Source,class QuadNormal,class Cancel>
class CachedSurfaceReader {
  TileCache &cache_;
  const Layout &l_;
  const FaceMap &map_;
  const StitchTopology &topo_;
  Binding expected_;
  U64 policy_;
  StitchBudget budget_;
  Source &source_;
  QuadNormal normal_;
  Cancel cancelled_;
 public:
  U64 hits=0,loads=0,raw_calls=0;
  CachedSurfaceReader(TileCache &c,const Layout &l,const FaceMap &map,
                      const StitchTopology &topo,Binding expected,U64 policy,
                      StitchBudget budget,Source &source,QuadNormal normal,Cancel cancelled)
      :cache_(c),l_(l),map_(map),topo_(topo),expected_(expected),policy_(policy),
       budget_(budget),source_(source),normal_(normal),cancelled_(cancelled){}
  Binding binding()const{return source_.binding();}
  bool read(Sample s,Surface &out){
    auto tile=l_.owner(s);
    if(!tile)throw Status::invalid;
    auto r=cached_stitched_tile(cache_,l_,map_,topo_,*tile,expected_,policy_,budget_,
                                source_,normal_,cancelled_);
    if(r.status!=Status::ok)throw r.status;
    auto rect=*l_.rect(*tile);
    U64 i=U64(s.y-rect.y0)*(rect.x1-rect.x0+1)+s.x-rect.x0;
    if(!r.lease || i>=r.lease->size())throw Status::invalid;
    out=(*r.lease)[std::size_t(i)];
    if(r.hit)++hits;else ++loads;
    raw_calls+=r.raw_calls;
    return true;
  }
};
} // namespace vme
