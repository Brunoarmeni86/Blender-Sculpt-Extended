// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME02-C2: bounded, read-only regional reference for the full displaced
 * CCG initialization sequence. No persistent writes or native leases.
 * Topology and raw evaluator must be immutable for the entire request. */
#include "vme_raw_query.hh"
#include <memory_resource>
#include <atomic>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace vme {
using Vec3 = std::array<float,3>;
struct Corner { U64 vertex,edge; };
struct EdgeUse { U64 grid,next; bool forward; };
struct GridInfo { U64 start,count,vertex,edge,prev,next; };
class StitchTopology {
  std::vector<GridInfo> grids_;
  std::unordered_map<U64,std::vector<U64>> vertices_;
  std::unordered_map<U64,std::vector<EdgeUse>> edges_;
 public:
  static std::optional<StitchTopology> make(
      const std::vector<std::vector<Corner>> &faces,
      const std::unordered_map<U64,std::array<U64,2>> &edges)
  {
    if (faces.empty()) return {};
    StitchTopology t;
    for (const auto &f:faces) {
      if (f.size()<3) return {};
      std::unordered_set<U64> vertices,edge_ids;
      U64 start=t.grids_.size(), end;
      if (!add(start,f.size(),end) || end>t.grids_.max_size()) return {};
      for (U64 i=0;i<f.size();++i) {
        const U64 next=(i+1)%f.size(),prev=(i+f.size()-1)%f.size();
        const auto c=f[i];
        if (!vertices.insert(c.vertex).second || !edge_ids.insert(c.edge).second) return {};
        auto e=edges.find(c.edge);
        if (e==edges.end() || e->second[0]==e->second[1]) return {};
        bool forward=e->second[0]==c.vertex && e->second[1]==f[next].vertex;
        bool reverse=e->second[1]==c.vertex && e->second[0]==f[next].vertex;
        if (!forward && !reverse) return {};
        t.grids_.push_back({start,U64(f.size()),c.vertex,c.edge,start+prev,start+next});
        t.vertices_[c.vertex].push_back(start+i);
        t.edges_[c.edge].push_back({start+i,start+next,forward});
      }
    }
    return t;
  }
  U64 grids() const { return grids_.size(); }
  const GridInfo &grid(U64 g) const { return grids_.at(std::size_t(g)); }
  const std::vector<U64> &vertex(U64 v) const { return vertices_.at(v); }
  const std::vector<EdgeUse> &edge(U64 e) const { return edges_.at(e); }
};
struct Surface { Vec3 position,normal; float mask; };
static_assert(sizeof(Surface)==28,"expected seven floats");
/* One quota shared by all concurrent request-local PMR resources.
 * Actual requested allocation bytes are charged, including rehash overlap.
 * Shared ownership keeps the counter alive until the last resource dies. */
class ScratchQuota {
  const U64 limit_;
  std::atomic<U64> live_{0},peak_{0};
 public:
  explicit ScratchQuota(U64 limit):limit_(limit){}
  ScratchQuota(const ScratchQuota &)=delete;
  ScratchQuota &operator=(const ScratchQuota &)=delete;
  bool charge(U64 bytes){
    U64 old=live_.load(std::memory_order_relaxed);
    do {
      if(bytes>limit_-old)return false;
    }while(!live_.compare_exchange_weak(old,old+bytes,std::memory_order_relaxed));
    U64 next=old+bytes,high=peak_.load(std::memory_order_relaxed);
    while(high<next && !peak_.compare_exchange_weak(high,next,std::memory_order_relaxed)){}
    return true;
  }
  void release(U64 bytes) noexcept {live_.fetch_sub(bytes,std::memory_order_relaxed);}
  U64 live()const{return live_.load(std::memory_order_relaxed);}
  U64 peak()const{return peak_.load(std::memory_order_relaxed);}
  U64 limit()const{return limit_;}
};
struct StitchBudget {
  U64 max_raw_calls,max_cache_entries,max_output_bytes;
  U64 max_scratch_bytes=8*1024*1024;
  std::shared_ptr<ScratchQuota> shared_scratch{};
};
struct StitchResult {
  Status status; U64 raw_calls,cache_entries; std::vector<Surface> values;
  U64 scratch_peak_bytes=0;
};
class ScratchLimit final : public std::bad_alloc {};
// Charge all bytes requested by PMR map nodes AND bucket arrays, including
// transient overlap during rehash. Does not charge upstream allocator padding,
// object stack, output vector, native callback or topology descriptors.
class ScratchResource final : public std::pmr::memory_resource {
  U64 limit_,live_=0,peak_=0;
  std::shared_ptr<ScratchQuota> shared_;
  void *do_allocate(std::size_t bytes,std::size_t alignment) override {
    if(bytes>limit_-live_ || (shared_ && !shared_->charge(bytes)))throw ScratchLimit{};
    void *p;
    try {p=std::pmr::new_delete_resource()->allocate(bytes,alignment);}
    catch(...){if(shared_)shared_->release(bytes);throw;}
    live_+=bytes;peak_=std::max(peak_,live_);return p;
  }
  void do_deallocate(void *p,std::size_t bytes,std::size_t alignment) override {
    std::pmr::new_delete_resource()->deallocate(p,bytes,alignment);
    live_-=bytes;
    if(shared_)shared_->release(bytes);
  }
  bool do_is_equal(const std::pmr::memory_resource &other)const noexcept override {
    return this==&other;
  }
 public:
  explicit ScratchResource(U64 limit,std::shared_ptr<ScratchQuota> shared={})
      :limit_(limit),shared_(std::move(shared)){}
  U64 peak()const{return peak_;}
  U64 live()const{return live_;}
};

inline bool finite(const Vec3 &v) {
  return std::all_of(v.begin(),v.end(),[](float f){return std::isfinite(f);});
}
inline Surface checked(Surface v) {
  if (!finite(v.position) || !finite(v.normal) || !std::isfinite(v.mask))
    throw Status::nonfinite;
  return v;
}
inline void accumulate(Surface &a,const Surface &b) {
  for (int i=0;i<3;++i) { a.position[i]+=b.position[i];a.normal[i]+=b.normal[i]; }
  a.mask+=b.mask;
}
inline Surface scale(Surface a,float f) {
  for (int i=0;i<3;++i) { a.position[i]*=f;a.normal[i]*=f; }
  a.mask*=f;return checked(a);
}
inline Surface pair_surface(Surface a,const Surface &b) {
  accumulate(a,b);return scale(a,0.5f);
}

/* Per-request caches only. Each cache entry and each raw callback is
 * admitted separately; payload budget is not total allocator memory.
 * Normal policy must implement native winding and normalization. */
template<class Source,class QuadNormal,class Cancel>
class StitchRequest {
  const Layout &l_;
  const FaceMap &m_;
  const StitchTopology &t_;
  Binding binding_;
  StitchBudget budget_;
  Source &source_;
  QuadNormal &normal_;
  Cancel &cancel_;
  ScratchResource scratch_; // must outlive all three maps
  std::pmr::unordered_map<U64,Raw> raw_;
  std::pmr::unordered_map<U64,Vec3> cells_;
  std::pmr::unordered_map<U64,Surface> base_;
  U64 calls_=0;
  void live() {
    if (cancel_()) throw Status::cancelled;
    if (!(source_.binding()==binding_)) throw Status::stale;
  }
  void admit() {
    if (entries()>=budget_.max_cache_entries) throw Status::budget;
  }
  U64 index(Sample s) const {
    auto i=l_.index(s);
    if (!i) throw Status::invalid;
    return *i;
  }
  Raw raw(Sample s) {
    U64 i=index(s);
    auto it=raw_.find(i);
    if (it!=raw_.end()) return it->second;
    live();admit();
    if (calls_>=budget_.max_raw_calls) throw Status::budget;
    auto p=m_.ptex(l_,s);
    if (!p) throw Status::invalid;
    Raw r{};++calls_;
    if (!source_.evaluate(s,*p,r)) throw Status::evaluator_refused;
    if (!finite(r.position) || !std::isfinite(r.mask)) throw Status::nonfinite;
    live();
    raw_.emplace(i,r);return r;
  }
  Vec3 cell(U64 g,unsigned x,unsigned y) {
    if (x>=l_.cells() || y>=l_.cells()) throw Status::invalid;
    U64 i=index({g,x,y});
    auto it=cells_.find(i);
    if (it!=cells_.end()) return it->second;
    // Native normal_quad_v3 input winding: lower-left, lower-right,
    // upper-right, upper-left in CCG coordinates.
    auto a=raw({g,x,y+1}).position;
    auto b=raw({g,x+1,y+1}).position;
    auto c=raw({g,x+1,y}).position;
    auto d=raw({g,x,y}).position;
    auto n=normal_(a,b,c,d);
    if (!finite(n)) throw Status::nonfinite;
    admit();cells_.emplace(i,n);return n;
  }
  Surface base(Sample s) {
    U64 i=index(s);
    auto it=base_.find(i);
    if (it!=base_.end()) return it->second;
    auto r=raw(s);
    Vec3 n{};unsigned count=0;
    const auto g=s.grid;const auto x=s.x,y=s.y,N=l_.cells();
    auto append=[&](unsigned cx,unsigned cy) {
      auto v=cell(g,cx,cy);
      for (int c=0;c<3;++c) n[c]+=v[c];
      ++count;
    };
    if (x<N && y<N) append(x,y);
    if (x>=1) {
      if (y<N) append(x-1,y);
      if (y>=1) append(x-1,y-1);
    }
    if (y>=1 && x<N) append(x,y-1);
    const float weight=1.0f/float(count);
    for (auto &v:n) v*=weight;
    Surface out=checked({r.position,n,r.mask});
    admit();base_.emplace(i,out);return out;
  }
  // Inner-face pair occurs twice in full displaced initial build.
  Surface inner_pair(Sample a,Sample b) {
    auto v=pair_surface(base(a),base(b));
    return pair_surface(v,v);
  }
  Surface repeated(Surface value,U64 count) {
    Surface sum{};
    for (U64 i=0;i<count;++i) { live();accumulate(sum,value); }
    return scale(sum,1.0f/float(count));
  }
  Surface edge_value(U64 edge,unsigned along) {
    const auto &uses=t_.edge(edge);
    const unsigned N=l_.cells();
    Surface sum{},first{};
    for (const auto &use:uses) {
      live();
      unsigned u=use.forward?along:2*N-along;
      Surface v{};
      if (u==N) v=inner_pair({use.grid,N,0},{use.next,0,N});
      else if (u<N) v=base({use.grid,N,N-u});
      else v=base({use.next,u-N,N});
      if (uses.size()==1) return v;
      accumulate(sum,v);
    }
    first=scale(sum,1.0f/float(uses.size()));
    return repeated(first,uses.size());
  }
 public:
  StitchRequest(const Layout &l,const FaceMap &m,const StitchTopology &t,
                Binding binding,StitchBudget budget,Source &source,QuadNormal &normal,Cancel &cancel)
      :l_(l),m_(m),t_(t),binding_(binding),budget_(budget),source_(source),normal_(normal),cancel_(cancel),
       scratch_(budget.max_scratch_bytes,budget.shared_scratch),raw_(&scratch_),cells_(&scratch_),base_(&scratch_) {}
  U64 calls() const {return calls_;}
  U64 scratch_peak()const{return scratch_.peak();}
  U64 entries() const {return U64(raw_.size())+cells_.size()+base_.size();}
  Surface sample(Sample s) {
    live();index(s);
    const auto &g=t_.grid(s.grid);
    const unsigned x=s.x,y=s.y,N=l_.cells();
    if (x==N && y==N) {
      const auto &group=t_.vertex(g.vertex);
      if (group.size()==1) return base(s);
      Surface sum{};
      for (U64 grid:group) {live();accumulate(sum,base({grid,N,N}));}
      return repeated(scale(sum,1.0f/float(group.size())),group.size());
    }
    if (x==N || y==N) {
      const auto &a=x==N?g:t_.grid(g.prev);
      const auto &uses=t_.edge(a.edge);
      auto use=std::find_if(uses.begin(),uses.end(),[&](const EdgeUse &e){
        return e.grid==(x==N?s.grid:g.prev);
      });
      if (use==uses.end()) throw Status::invalid;
      unsigned u=x==N?N-y:N+x;
      return edge_value(a.edge,use->forward?u:2*N-u);
    }
    if (x==0 && y==0) {
      Surface sum{};
      for (U64 i=0;i<g.count;++i) {live();accumulate(sum,base({g.start+i,0,0}));}
      return repeated(scale(sum,1.0f/float(g.count)),g.count);
    }
    if (x==0) return inner_pair({g.prev,y,0},s);
    if (y==0) return inner_pair(s,{g.next,0,x});
    return base(s);
  }
  void finish() {live();}
};

template<class Source,class QuadNormal,class Cancel>
StitchResult query_stitched_tile(const Layout &l,const FaceMap &map,const StitchTopology &topo,
                                Tile tile,Binding expected,StitchBudget budget,
                                Source &source,QuadNormal normal,Cancel cancelled)
{
  auto r=l.rect(tile);
  if (!r || topo.grids()!=l.grids() || map.grids()!=l.grids() ||
      !expected.valid() || expected.level!=l.level() ||
      map.patches()>U64(std::numeric_limits<int>::max())) return {Status::invalid,0,0,{}};
  U64 count,bytes;
  if (!mul(r->x1-r->x0+1,r->y1-r->y0+1,count) || !mul(count,sizeof(Surface),bytes) ||
      bytes>budget.max_output_bytes || count>std::vector<Surface>().max_size() ||
      !budget.max_raw_calls || !budget.max_cache_entries || !budget.max_scratch_bytes)
    return {Status::budget,0,0,{}};
  try {
    StitchRequest<Source,QuadNormal,Cancel> req(l,map,topo,expected,budget,source,normal,cancelled);
    try {
      req.finish();
      std::vector<Surface> staged;staged.reserve(std::size_t(count));
      for(unsigned y=r->y0;y<=r->y1;++y)
        for(unsigned x=r->x0;x<=r->x1;++x) staged.push_back(req.sample({tile.grid,x,y}));
      req.finish();
      return {Status::ok,req.calls(),req.entries(),std::move(staged),req.scratch_peak()};
    }
    catch(Status s) {return {s,req.calls(),req.entries(),{},req.scratch_peak()};}
    catch(const ScratchLimit &) {return {Status::budget,req.calls(),req.entries(),{},req.scratch_peak()};}
    catch(const std::bad_alloc &) {return {Status::allocation_failed,req.calls(),req.entries(),{},req.scratch_peak()};}
    catch(const std::length_error &) {return {Status::allocation_failed,req.calls(),req.entries(),{},req.scratch_peak()};}
  }
  catch(const ScratchLimit &) {return {Status::budget,0,0,{}};}
  catch(const std::bad_alloc &) {return {Status::allocation_failed,0,0,{}};}
  catch(const std::length_error &) {return {Status::allocation_failed,0,0,{}};}
}
} // namespace vme
