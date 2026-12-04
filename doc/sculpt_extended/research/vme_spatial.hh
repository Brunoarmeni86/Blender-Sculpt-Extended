// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME04-A1: exact final-surface tile bounds and immutable spatial hierarchy.
 * Initial construction streams ALL full-resolution tiles once. No global
 * CCG, triangles or resident tile leases. Bounds cover native cell triangles
 * only when supplied tiles really contain the final stitched positions.
 * Immutable native snapshot/policy remains the caller's responsibility. */
#include "vme_tile_batch.hh"
#include <memory>

namespace vme {
struct Bounds {
  Vec3 lo,hi;
  bool valid()const{
    if(!finite(lo)||!finite(hi))return false;
    for(int k=0;k<3;++k)if(lo[k]>hi[k])return false;
    return true;
  }
  void include(Vec3 p){
    for(int k=0;k<3;++k){lo[k]=std::min(lo[k],p[k]);hi[k]=std::max(hi[k],p[k]);}
  }
  void include(const Bounds &b){include(b.lo);include(b.hi);}
  bool overlaps(const Bounds &b)const{
    for(int k=0;k<3;++k)if(hi[k]<b.lo[k] || b.hi[k]<lo[k])return false;
    return true;
  }
};
inline std::optional<Bounds> exact_tile_bounds(const Layout &layout,Tile tile,const TileLease &lease){
  auto rect=layout.rect(tile);
  U64 n;
  if(!rect || !lease || !mul(rect->x1-rect->x0+1,rect->y1-rect->y0+1,n) ||
     lease->size()!=n || !n)return {};
  const auto p=lease->front().position;
  Bounds b{p,p};
  for(const auto &s:*lease){
    if(!finite(s.position))return {};
    b.include(s.position);
  }
  return b;
}
struct SpatialBudget {U64 max_tiles,max_metadata_bytes,max_raw_calls;};
struct SpatialQueryBudget {U64 max_visits,max_candidates;};
struct SpatialQuery {Status status;U64 visits=0;std::vector<Tile> candidates;};
struct SpatialBuild;
class SpatialTree {
  struct Leaf {Bounds bounds;Tile tile;};
  struct Node {
    Bounds bounds{};
    U64 left=0,right=0;
    Tile tile{};
    bool leaf=false;
  };
  Binding binding_;
  U64 policy_,grids_,tiles_,nodes_,used_=0;
  unsigned tile_cells_;
  std::unique_ptr<Node[]> data_;
  SpatialTree(Binding binding,U64 policy,const Layout &l,U64 tiles,U64 nodes)
      :binding_(binding),policy_(policy),grids_(l.grids()),tiles_(tiles),nodes_(nodes),
       tile_cells_(l.tile_cells()),data_(new Node[std::size_t(nodes)]){}
  U64 build(Leaf *first,Leaf *last){
    const U64 index=used_++;
    Node &n=data_[std::size_t(index)];
    n.bounds=first->bounds;
    for(auto p=first+1;p!=last;++p)n.bounds.include(p->bounds);
    if(last-first==1){n.leaf=true;n.tile=first->tile;return index;}
    int axis=0;
    for(int k=1;k<3;++k)
      if(double(n.bounds.hi[k])-n.bounds.lo[k]>double(n.bounds.hi[axis])-n.bounds.lo[axis])axis=k;
    auto mid=first+(last-first)/2;
    std::nth_element(first,mid,last,[axis](const Leaf &a,const Leaf &b){
      const double ca=double(a.bounds.lo[axis])+a.bounds.hi[axis];
      const double cb=double(b.bounds.lo[axis])+b.bounds.hi[axis];
      return ca!=cb?ca<cb:tile_order(a.tile)<tile_order(b.tile);
    });
    n.left=build(first,mid);n.right=build(mid,last);
    return index;
  }
  template<class Live> void collect(U64 i,const Bounds &box,SpatialQueryBudget budget,
                                    SpatialQuery &out,Live &live)const{
    if(auto s=live();s!=Status::ok)throw s;
    if(out.visits>=budget.max_visits)throw Status::budget;
    ++out.visits;
    const Node &n=data_[std::size_t(i)];
    if(!n.bounds.overlaps(box))return;
    if(n.leaf){
      if(out.candidates.size()>=budget.max_candidates)throw Status::budget;
      out.candidates.push_back(n.tile);return;
    }
    collect(n.left,box,budget,out,live);collect(n.right,box,budget,out,live);
  }
 public:
  SpatialTree(const SpatialTree &)=delete;
  SpatialTree &operator=(const SpatialTree &)=delete;
  U64 tiles()const{return tiles_;}
  U64 resident_bytes()const{return nodes_*sizeof(Node);}
  static std::optional<U64> build_bytes(const Layout &l){
    U64 tiles,nodes,a,b,total;
    if(!mul(l.axis(),l.axis(),tiles) || !mul(tiles,l.grids(),tiles) ||
       !tiles || !mul(tiles,2,nodes) ||
       !mul(nodes-1,sizeof(Node),a) || !mul(tiles,sizeof(Leaf),b) ||
       !add(a,b,total) || a>std::numeric_limits<std::size_t>::max() ||
       b>std::numeric_limits<std::size_t>::max() ||
       tiles>U64(std::numeric_limits<std::ptrdiff_t>::max())/sizeof(Leaf))return {};
    return total;
  }
  template<class Source,class Load,class Cancel>
  static SpatialBuild create(const Layout &l,Binding expected,U64 policy,SpatialBudget budget,
                             Source &source,Load load,Cancel cancelled);
  template<class Source,class Cancel>
  SpatialQuery query_box(const Layout &l,Binding expected,U64 policy,const Bounds &box,
                         SpatialQueryBudget budget,Source &source,Cancel cancelled)const{
    SpatialQuery out{Status::ok,0,{}};
    auto live=[&](){
      if(cancelled())return Status::cancelled;
      return source.binding()==binding_?Status::ok:Status::stale;
    };
    if(!(expected==binding_) || policy!=policy_ || l.grids()!=grids_ ||
       l.level()!=binding_.level || l.tile_cells()!=tile_cells_)return {Status::stale,0,{}};
    if(!box.valid())return {Status::invalid,0,{}};
    try{
      if(auto s=live();s!=Status::ok)throw s;
      collect(0,box,budget,out,live);
      if(auto s=live();s!=Status::ok)throw s;
      std::sort(out.candidates.begin(),out.candidates.end(),
                [](Tile a,Tile b){return tile_order(a)<tile_order(b);});
      return out;
    }catch(Status s){return {s,out.visits,{}};}
     catch(const std::bad_alloc &){return {Status::allocation_failed,out.visits,{}};}
     catch(const std::length_error &){return {Status::allocation_failed,out.visits,{}};}
  }
};
struct SpatialBuild {Status status;U64 tiles_read=0,raw_calls=0;std::unique_ptr<SpatialTree> tree;};
template<class Source,class Load,class Cancel>
SpatialBuild SpatialTree::create(const Layout &l,Binding expected,U64 policy,SpatialBudget budget,
                                 Source &source,Load load,Cancel cancelled)
{
  SpatialBuild out{Status::ok,0,0,{}};
  auto fail=[&](Status s){return SpatialBuild{s,out.tiles_read,out.raw_calls,{}};};
  auto live=[&](){
    if(cancelled())return Status::cancelled;
    return source.binding()==expected?Status::ok:Status::stale;
  };
  if(!expected.valid() || expected.level!=l.level() || !policy)return fail(Status::invalid);
  auto bytes=build_bytes(l);
  U64 tiles;
  if(!bytes || !mul(l.axis(),l.axis(),tiles) || !mul(tiles,l.grids(),tiles) ||
     tiles>budget.max_tiles || *bytes>budget.max_metadata_bytes)return fail(Status::budget);
  try{
    if(auto s=live();s!=Status::ok)return fail(s);
    std::unique_ptr<Leaf[]> leaves(new Leaf[std::size_t(tiles)]);
    for(U64 grid=0;grid<l.grids();++grid)for(unsigned y=0;y<l.axis();++y)
      for(unsigned x=0;x<l.axis();++x){
        if(auto s=live();s!=Status::ok)return fail(s);
        Tile tile{grid,x,y};
        // Loader must apply this remaining raw call budget BEFORE evaluating.
        auto tile_data=load(tile,budget.max_raw_calls-out.raw_calls);
        if(tile_data.raw_calls>budget.max_raw_calls-out.raw_calls)return fail(Status::budget);
        out.raw_calls+=tile_data.raw_calls;
        if(tile_data.status!=Status::ok)return fail(tile_data.status);
        auto bounds=exact_tile_bounds(l,tile,tile_data.lease);
        if(!bounds)return fail(Status::invalid);
        leaves[std::size_t(out.tiles_read++)]={*bounds,tile};
        // Lease released here. No global high-resolution surface allocation.
      }
    if(auto s=live();s!=Status::ok)return fail(s);
    auto tree=std::unique_ptr<SpatialTree>(new SpatialTree(expected,policy,l,tiles,tiles*2-1));
    tree->build(leaves.get(),leaves.get()+std::size_t(tiles));
    if(auto s=live();s!=Status::ok)return fail(s);
    if(tree->used_!=tree->nodes_)return fail(Status::invalid);
    out.tree=std::move(tree);return out;
  }catch(Status s){return fail(s);}
   catch(const std::bad_alloc &){return fail(Status::allocation_failed);}
   catch(const std::length_error &){return fail(Status::allocation_failed);}
}
} // namespace vme
