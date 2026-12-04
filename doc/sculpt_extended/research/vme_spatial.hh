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
/* Finite binary32 origin/direction, finite nonnegative ray interval. Keep
 * the ray parameter in double; do not normalize or change its units. */
struct Ray {
  Vec3 origin,direction;
  double t_min,t_max;
  bool valid()const{
    return finite(origin) && finite(direction) &&
      (direction[0]!=0 || direction[1]!=0 || direction[2]!=0) &&
      std::isfinite(t_min) && std::isfinite(t_max) && t_min>=0 && t_min<=t_max;
  }
};
struct RayInterval {double near,far;};
/* Round outward at subtraction AND division. Inputs are exact float32
 * values converted to double. Slabs touching at an endpoint are candidates.
 * Requires ordinary IEEE arithmetic (no fast-math / flush-to-zero). */
inline std::optional<RayInterval> conservative_ray_interval(const Ray &ray,const Bounds &b){
  if(!ray.valid() || !b.valid())return {};
  const double inf=std::numeric_limits<double>::infinity();
  double near=ray.t_min,far=ray.t_max;
  for(int k=0;k<3;++k){
    const double d=ray.direction[k],o=ray.origin[k];
    if(d==0){
      if(o<double(b.lo[k]) || o>double(b.hi[k]))return {};
      continue;
    }
    const double lo=double(b.lo[k])-o,hi=double(b.hi[k])-o;
    const double min_n=d>0?std::nextafter(lo,-inf):std::nextafter(hi,inf);
    const double max_n=d>0?std::nextafter(hi,inf):std::nextafter(lo,-inf);
    const double a=std::nextafter(min_n/d,-inf),z=std::nextafter(max_n/d,inf);
    near=std::max(near,a);far=std::min(far,z);
    if(near>far)return {};
  }
  return RayInterval{near,far};
}
struct RayCandidate {Tile tile;RayInterval interval;};
struct RayQuery {Status status;U64 visits=0;std::vector<RayCandidate> candidates;};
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
  template<class Live> void collect_ray(U64 i,const Ray &ray,SpatialQueryBudget budget,
                                        RayQuery &out,Live &live)const{
    if(auto s=live();s!=Status::ok)throw s;
    if(out.visits>=budget.max_visits)throw Status::budget;
    ++out.visits;
    const Node &n=data_[std::size_t(i)];
    auto interval=conservative_ray_interval(ray,n.bounds);
    if(!interval)return;
    if(n.leaf){
      if(out.candidates.size()>=budget.max_candidates)throw Status::budget;
      out.candidates.push_back({n.tile,*interval});return;
    }
    collect_ray(n.left,ray,budget,out,live);
    collect_ray(n.right,ray,budget,out,live);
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
  /* All-or-none broad-phase candidate query, ordered by conservative entry
   * parameter and stable tile key. A candidate is NOT a surface hit.
   * Do not turn unavailable geometry or budget refusal into a miss. */
  template<class Source,class Cancel>
  RayQuery query_ray(const Layout &l,Binding expected,U64 policy,const Ray &ray,
                     SpatialQueryBudget budget,Source &source,Cancel cancelled)const{
    RayQuery out{Status::ok,0,{}};
    auto live=[&](){
      if(cancelled())return Status::cancelled;
      return source.binding()==binding_?Status::ok:Status::stale;
    };
    if(!(expected==binding_) || policy!=policy_ || l.grids()!=grids_ ||
       l.level()!=binding_.level || l.tile_cells()!=tile_cells_)return {Status::stale,0,{}};
    if(!ray.valid())return {Status::invalid,0,{}};
    try{
      if(auto s=live();s!=Status::ok)throw s;
      collect_ray(0,ray,budget,out,live);
      std::sort(out.candidates.begin(),out.candidates.end(),[](const auto &a,const auto &b){
        return a.interval.near!=b.interval.near?a.interval.near<b.interval.near:
               tile_order(a.tile)<tile_order(b.tile);
      });
      if(auto s=live();s!=Status::ok)throw s;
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
