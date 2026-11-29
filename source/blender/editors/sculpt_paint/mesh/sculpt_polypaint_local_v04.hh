/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "sculpt_polypaint_blur_v01_math.hh"
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <limits>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <cmath>
#include <cstddef>
#include <cstdint>
namespace blender::ed::sculpt_paint::color::color_local_v04 {
using RGBA=std::array<float,4>;
/* One bounded retained buffer across threads and template instantiations.
 * The mutex covers only buffer ownership transfers, never graph computation. */
struct GraphScratch {
  std::mutex mutex;
  std::vector<RGBA> colors;
};
inline GraphScratch &graph_scratch() {
  static GraphScratch cache;
  return cache;
}
inline size_t bounded_reserve_hint(size_t count,size_t extra,size_t limit) {
  if(count>=limit)return limit;
  return count+std::min(extra,limit-count);
}
struct UnitWeight { double operator()(int,int) const { return 1.0; } };
using GraphExecute=std::function<void(size_t,const std::function<void(size_t)> &)>;
struct PaintWrite { RGBA before; RGBA after; };
struct Result {
  /* Optional changed-only stream; maps remain the default public contract. */
  std::vector<std::pair<int,PaintWrite>> delta_stream;
  std::vector<std::pair<int,RGBA>> compact_deltas;
  size_t parallel_batches=0;
  size_t pp08h_neighbor_hits=0,pp08h_neighbor_misses=0;
  std::unordered_map<int,RGBA> source;
  std::unordered_map<int,RGBA> writes;
  size_t groups=0;
  size_t sampled_count=0;
};
struct PaintResult {
  /* Each physical sample is emitted once. Sequential storage avoids one heap
   * allocation and a bucket entry per changed sample on broad Paint dabs. */
  std::vector<std::pair<int,PaintWrite>> writes;
  std::vector<std::pair<int,RGBA>> deltas;
  size_t samples=0;
  size_t groups=0;
};

/* Paint does not need neighbor rings. Fuse duplicate closure, source sampling
 * and transformation into one pass instead of constructing the generic
 * group/owner/candidate graph used by Blur and Smear. Shared CCG samples keep
 * the same conservative minimum influence and averaged source color. */
template<class Influence,class Sample,class Duplicates,class Hidden,class Transform>
bool calculate_paint(const Influence &influence,
                     Sample sample,
                     Duplicates duplicates,
                     Hidden hidden,
                     PaintResult &result,
                     size_t max_source,
                     Transform transform,bool compact_delta=false)
{
  result=PaintResult{};
  if(influence.size()>max_source)return false;
  for(const auto &entry:influence)if(!std::isfinite(entry.second))return false;
  const size_t reserve_hint=bounded_reserve_hint(influence.size(),influence.size()/8+8,max_source);
  if(compact_delta)result.deltas.reserve(influence.size());
  else result.writes.reserve(influence.size());
  auto emit=[&](int i,const RGBA &before,const RGBA &after){
    if(compact_delta){RGBA d;for(int c=0;c<4;++c)d[c]=after[c]-before[c];
      result.deltas.emplace_back(i,d);}
    else result.writes.emplace_back(i,PaintWrite{before,after});
  };
  std::unordered_set<int> visited;
  visited.max_load_factor(0.7f);
  /* Only seam samples enter this set. Reserving for every active interior
   * sample made broad strokes pay for a second dense hash table. */
  visited.reserve(std::min<size_t>(reserve_hint,influence.size()/16+64));
  std::vector<int> members;
  members.reserve(8);
  std::vector<RGBA> member_sources;
  member_sources.reserve(8);
  /* Paint has no neighbor reduction, so active sample order cannot affect the
   * result. Iterate the already-built influence table directly instead of
   * allocating and sorting 100k-300k indices for every symmetry pass. CCG
   * duplicate members are still sorted locally to preserve their exact mean. */
  for(const auto &active_entry:influence){
    if(active_entry.second<=0)continue;
    const int root=active_entry.first;
    /* Interior samples cannot be duplicates of a seam sample. Process them
     * without visited-set lookups, duplicate closure, or member sorting. */
    const auto root_copies=duplicates(root);
    if(root_copies.size()==0){
      if(result.samples>=max_source)return false;
      RGBA before;
      if(!sample(root,before))return false;
      for(const float value:before)if(!std::isfinite(value))return false;
      result.samples++;
      result.groups++;
      if(hidden(root))continue;
      RGBA out;
      if(!transform(root,before,active_entry.second,out))return false;
      for(const float value:out)if(!std::isfinite(value))return false;
      if(out!=before)emit(root,before,out);
      continue;
    }
    if(visited.find(root)!=visited.end())continue;
    if(result.samples>=max_source)return false;
    members.clear();members.push_back(root);
    auto append_member=[&](int copy){
      if(std::find(members.begin(),members.end(),copy)!=members.end())return true;
      if(members.size()>=max_source-result.samples)return false;
      members.push_back(copy);return true;
    };
    for(const int copy:root_copies)if(!append_member(copy))return false;
    for(size_t k=0;k<members.size();k++){
      if(k==0)continue;
      for(const int copy:duplicates(members[k])){
        if(!append_member(copy))return false;
      }
    }
    std::sort(members.begin(),members.end());
    member_sources.clear();
    RGBA mean{};
    float factor=1.0f;
    bool protected_sample=false;
    for(const int i:members){
      if(!visited.insert(i).second)return false;
      if(result.samples>=max_source)return false;
      RGBA rgba;
      if(!sample(i,rgba))return false;
      for(int c=0;c<4;c++){
        if(!std::isfinite(rgba[c]))return false;
        mean[c]+=rgba[c];
        if(!std::isfinite(mean[c]))return false;
      }
      result.samples++;
      member_sources.push_back(rgba);
      const auto found=influence.find(i);
      factor=std::min(factor,found==influence.end()?0.0f:found->second);
      protected_sample|=hidden(i);
    }
    result.groups++;
    if(factor<=0||protected_sample)continue;
    for(float &value:mean)value/=float(members.size());
    RGBA out;
    if(!transform(members.front(),mean,factor,out))return false;
    for(const float value:out)if(!std::isfinite(value))return false;
    for(size_t member_index=0;member_index<members.size();member_index++){
      const int i=members[member_index];
      const RGBA &before=member_sources[member_index];
      if(out!=before)emit(i,before,out);
    }
  }
  return true;
}
/* PP07: parallel independent interior samples, then the original serial seam
 * solver. Influence must be a sorted, unique vector-like factor stream.
 * The caller guarantees interior samples cannot belong to a seam and that
 * sample/hidden/transform are read-only and thread-safe for interior samples.
 * execute must join all chunks before returning. No live color is published. */
template<class Influence,class Sample,class Duplicates,class Hidden,class Transform,
         class Interior,class Execute>
bool calculate_paint_partitioned(const Influence &influence,Sample sample,Duplicates duplicates,
                                 Hidden hidden,PaintResult &result,size_t max_source,
                                 Transform transform,Interior interior,Execute execute)
{
  result=PaintResult{};
  if(influence.size()>max_source)return false;
  constexpr size_t chunk_size=4096;
  const size_t count=influence.size();
  const size_t chunks=count/chunk_size+size_t(count%chunk_size!=0);
  struct Chunk {
    Influence seam;
    PaintResult paint;
    bool ok=true;
  };
  std::vector<Chunk> partial(chunks);
  execute(chunks,[&](size_t k){
    auto &chunk=partial[k];
    const size_t begin=k*chunk_size,end=begin+std::min(chunk_size,count-begin);
    chunk.paint.deltas.reserve(end-begin);
    for(size_t j=begin;j<end;++j){
      const auto &entry=influence[j];
      if(!std::isfinite(entry.second)){chunk.ok=false;return;}
      if(entry.second<=0)continue;
      if(!interior(entry.first)){chunk.seam.push_back(entry);continue;}
      RGBA before,out;
      if(!sample(entry.first,before)){chunk.ok=false;return;}
      for(float v:before)if(!std::isfinite(v)){chunk.ok=false;return;}
      ++chunk.paint.samples;++chunk.paint.groups;
      if(hidden(entry.first))continue;
      if(!transform(entry.first,before,entry.second,out)){chunk.ok=false;return;}
      for(float v:out)if(!std::isfinite(v)){chunk.ok=false;return;}
      if(out!=before){
        RGBA delta;
        for(int c=0;c<4;++c)delta[c]=out[c]-before[c];
        chunk.paint.deltas.emplace_back(entry.first,delta);
      }
    }
  });
  Influence seam;
  size_t changed=0;
  for(const auto &chunk:partial){
    if(!chunk.ok||chunk.paint.samples>max_source-result.samples)return false;
    result.samples+=chunk.paint.samples;
    result.groups+=chunk.paint.groups;
    changed+=chunk.paint.deltas.size();
    seam.insert(seam.end(),chunk.seam.begin(),chunk.seam.end());
  }
  PaintResult boundary;
  if(!calculate_paint(seam,sample,duplicates,hidden,boundary,max_source-result.samples,transform,true))return false;
  result.samples+=boundary.samples;result.groups+=boundary.groups;
  result.deltas.reserve(changed+boundary.deltas.size());
  for(const auto &chunk:partial)
    result.deltas.insert(result.deltas.end(),chunk.paint.deltas.begin(),chunk.paint.deltas.end());
  result.deltas.insert(result.deltas.end(),boundary.deltas.begin(),boundary.deltas.end());
  return true;
}
/* PP07B: grid-owned output, without a second global interior delta stream.
 * Input must be sorted, unique, non-negative CCG indices. Workers only read
 * immutable resident master colors. Seam resolution stays serial. */
struct GridPaintResult {
  struct Grid {
    int index=0;
    size_t begin=0,end=0,samples=0;
    std::vector<std::pair<int,RGBA>> deltas;
  };
  std::vector<Grid> grids;
  PaintResult boundary;
  size_t samples=0,groups=0,changed=0;
};
template<class Influence,class Sample,class Duplicates,class Hidden,class Transform,
         class GridSample,class GridHidden,class Execute>
bool calculate_paint_grids(const Influence &influence,int side,Sample sample,
                           Duplicates duplicates,Hidden hidden,Transform transform,
                           GridSample grid_sample,GridHidden grid_hidden,
                           GridPaintResult &result,size_t max_source,Execute execute)
{
  result=GridPaintResult{};
  if(side<2||side>46340||influence.size()>max_source)return false;
  const int area=side*side;
  Influence seam;
  int previous=-1;
  for(size_t j=0;j<influence.size();++j){
    const auto &entry=influence[j];
    if(entry.first<0||entry.first<=previous||!std::isfinite(entry.second))return false;
    previous=entry.first;
    const int grid=entry.first/area;
    if(result.grids.empty()||result.grids.back().index!=grid)
      result.grids.push_back({grid,j,j+1,0,{}});
    else result.grids.back().end=j+1;
    const int local=entry.first%area,x=local%side,y=local/side;
    if(x==0||y==0||x==side-1||y==side-1)seam.push_back(entry);
  }
  std::vector<unsigned char> failed(result.grids.size(),0);
  execute(result.grids.size(),[&](size_t k){
    auto &g=result.grids[k];
    g.deltas.reserve(g.end-g.begin);
    const int base=g.index*area;
    for(size_t j=g.begin;j<g.end;++j){
      const auto &entry=influence[j];
      if(entry.second<=0)continue;
      const int local=entry.first-base,x=local%side,y=local/side;
      if(x==0||y==0||x==side-1||y==side-1)continue;
      RGBA before,out;
      if(!grid_sample(g.index,local,before)){failed[k]=1;return;}
      for(float v:before)if(!std::isfinite(v)){failed[k]=1;return;}
      ++g.samples;
      if(grid_hidden(g.index,local))continue;
      if(!transform(entry.first,before,entry.second,out)){failed[k]=1;return;}
      for(float v:out)if(!std::isfinite(v)){failed[k]=1;return;}
      if(out!=before){
        RGBA d;
        for(int c=0;c<4;++c)d[c]=out[c]-before[c];
        g.deltas.emplace_back(local,d);
      }
    }
  });
  for(size_t k=0;k<result.grids.size();++k){
    const auto &g=result.grids[k];
    if(failed[k]||g.samples>max_source-result.samples)return false;
    result.samples+=g.samples;result.groups+=g.samples;result.changed+=g.deltas.size();
  }
  if(!calculate_paint(seam,sample,duplicates,hidden,result.boundary,
                      max_source-result.samples,transform,true))return false;
  result.samples+=result.boundary.samples;
  result.groups+=result.boundary.groups;
  result.changed+=result.boundary.deltas.size();
  return true;
}
/* PP07D: consume factors immediately after a node has calculated them.
 * Keep only seam and non-resident factors for the existing serial solver.
 * Callers guarantee each physical grid is visited exactly once per dab.
 * Resident colors are read-only and no master pixels are written here. */
template<class FactorAt,class Sample,class Hidden,class Transform,class Influence>
bool collect_paint_grid(int grid,int side,float strength,bool resident,
                        FactorAt factor_at,Sample sample,Hidden hidden,Transform transform,
                        GridPaintResult::Grid &out,Influence &serial)
{
  if(grid<0||side<2||side>46340)return false;
  const int area=side*side;
  if(grid>(std::numeric_limits<int>::max()-(area-1))/area)return false;
  const int base=grid*area;
  out.index=grid;out.samples=0;out.deltas.clear();
  for(int y=0;y<side;++y)for(int x=0;x<side;++x){
    const int local=y*side+x;
    const float raw=factor_at(local);
    if(raw<=0.f)continue;
    const float f=std::clamp(raw*strength,0.f,1.f);
    if(!std::isfinite(f)||f<=0.f)continue;
    const int i=base+local;
    if(!resident||x==0||y==0||x==side-1||y==side-1){
      serial.emplace_back(i,f);continue;
    }
    RGBA before,after;
    if(!sample(local,before))return false;
    for(float v:before)if(!std::isfinite(v))return false;
    ++out.samples;
    if(hidden(local))continue;
    if(!transform(i,before,f,after))return false;
    for(float v:after)if(!std::isfinite(v))return false;
    if(after!=before){
      RGBA delta;
      for(int c=0;c<4;++c)delta[c]=after[c]-before[c];
      out.deltas.emplace_back(local,delta);
    }
  }
  return true;
}
/* Physical indices are stable CCG indices. Duplicate closure includes copies
 * outside the captured PBVH nodes, whose missing influence is exactly zero.
 * Source colors are immutable until the caller publishes all staged grids. */
template<class Sample,class Duplicates,class Neighbors,class Hidden,class Weight=UnitWeight>
bool calculate(const std::unordered_map<int,float> &influence,Sample sample,
               Duplicates duplicates,Neighbors neighbors,Hidden hidden,Result &result,
               Weight weight=Weight{},bool two_ring=false,
               size_t max_source=std::numeric_limits<size_t>::max(),
               std::function<bool(int,const RGBA&,float,RGBA&)> transform={},bool changed_source_only=false,bool emit_delta_stream=false,
               bool compact_delta=false,GraphExecute execute={},bool cache_neighbors=false)
{
  result=Result{};
  if (influence.size()>max_source) { return false; }
  for(const auto &entry:influence)if(!std::isfinite(entry.second))return false;
  const size_t reserve_hint=bounded_reserve_hint(influence.size(),influence.size()/2+8,max_source);
  /* Reserve the public map only when needed by the selected storage route. */
  /* PP06.1: keep singleton groups inline. Seam fans retain arbitrary size. */
  const char *pp06_env=std::getenv("BLENDER_PP_DENSE_GRAPH_V01");
  const bool pp06=pp06_env&&std::strcmp(pp06_env,"1")==0;
  struct Group {
    size_t source_offset=0;
    RGBA mean{};
    int root=0;
    int member_offset=0;
    int member_count=1;
    float factor=1.0f;
    bool protected_sample() const { return member_count<0; }
    size_t count() const { return size_t(member_count<0?-member_count:member_count); }
    void protect() { if(member_count>0)member_count=-member_count; }
  };
  std::vector<int> member_pool;
  std::vector<int> member_scratch;
  auto member_at=[&](const Group &g,size_t k){
    return g.count()==1?g.root:member_pool[size_t(g.member_offset)+k];
  };
  const char *storage_env=std::getenv("BLENDER_PP_CONTIGUOUS_SOURCE_V01");
  const bool contiguous=storage_env&&std::strcmp(storage_env,"1")==0;
  /* Streaming is explicitly requested and requires contiguous source storage. */
  if(emit_delta_stream&&(!contiguous||!changed_source_only))return false;
  if(compact_delta&&!emit_delta_stream)return false;
  if(!contiguous)result.source.reserve(reserve_hint);
  const char *scratch_env=std::getenv("BLENDER_PP_GRAPH_SCRATCH_V01");
  const bool scratch=scratch_env&&std::strcmp(scratch_env,"1")==0;
  std::vector<RGBA> source_colors;
  if(scratch&&contiguous){
    auto &cache=graph_scratch();
    std::lock_guard<std::mutex> lock(cache.mutex);
    source_colors.swap(cache.colors);
  }
  source_colors.clear();
  struct ReturnColors {
    std::vector<RGBA> &local;
    bool enabled;
    ~ReturnColors(){
      if(!enabled||local.capacity()>8ull*1024*1024/sizeof(RGBA))return;
      local.clear();
      auto &cache=graph_scratch();
      std::lock_guard<std::mutex> lock(cache.mutex);
      if(local.capacity()>cache.colors.capacity())local.swap(cache.colors);
    }
  } return_colors{source_colors,scratch&&contiguous};
  std::vector<Group> groups;
  std::unordered_map<int,int> owner;
  /* PP06.2: sparse pages indexed by physical sample, with bounded storage.
   * Keep the original map as fallback for negative or widely scattered IDs. */
  const char *page_env=std::getenv("BLENDER_PP_PAGED_OWNER_V01");
  const bool paged=page_env&&std::strcmp(page_env,"1")==0;
  const char *adaptive_env=std::getenv("BLENDER_PP_ADAPTIVE_OWNER_V01");
  const bool adaptive=paged&&adaptive_env&&std::strcmp(adaptive_env,"1")==0;
  constexpr int page_size=256;
  constexpr size_t max_pages=8192;
  constexpr size_t max_pending_pages=8192;
  constexpr int promote_count=48;
  /* Sparse entries remain authoritative until the whole page is migrated. */
  std::unordered_map<int,int> pending_pages;
  std::unordered_map<int,std::array<int,page_size>> pages;
  groups.reserve(influence.size());
  if(!paged)owner.reserve(reserve_hint);
  int cached_page=-1;
  std::array<int,page_size> *cached_slots=nullptr;
  auto owner_get=[&](int i)->int {
    if(paged&&i>=0){
      const int key=i/page_size;
      if(cached_slots&&cached_page==key)return (*cached_slots)[i%page_size];
      const auto p=pages.find(key);
      if(p!=pages.end()){
        cached_page=key;cached_slots=&p->second;
        return (*cached_slots)[i%page_size];
      }
    }
    const auto f=owner.find(i);
    return f==owner.end()?-1:f->second;
  };
  auto owner_put=[&](int i,int id){
    if(paged&&i>=0){
      const int key=i/page_size;
      if(cached_slots&&cached_page==key){(*cached_slots)[i%page_size]=id;return;}
      auto p=pages.find(key);
      if(adaptive&&p==pages.end()){
        const auto inserted=owner.emplace(i,id);
        if(!inserted.second||pages.size()>=max_pages)return;
        auto pending=pending_pages.find(key);
        if(pending==pending_pages.end()){
          if(pending_pages.size()>=max_pending_pages)return;
          pending=pending_pages.emplace(key,0).first;
        }
        if(++pending->second<promote_count)return;
        p=pages.try_emplace(key).first;
        p->second.fill(-1);
        const int base=key*page_size;
        for(int slot=0;slot<page_size;++slot){
          const auto old=owner.find(base+slot);
          if(old!=owner.end()){
            p->second[slot]=old->second;
            owner.erase(old);
          }
        }
        pending_pages.erase(pending);
        cached_page=key;cached_slots=&p->second;
        return;
      }
      if(p==pages.end()&&pages.size()<max_pages){
        p=pages.try_emplace(i/page_size).first;
        p->second.fill(-1);
      }
      if(p!=pages.end()){
        cached_page=key;cached_slots=&p->second;
        (*cached_slots)[i%page_size]=id;
        return;
      }
    }
    owner.emplace(i,id);
  };
  auto get_group=[&](const int first)->int {
    const int found=owner_get(first);
    if (found>=0) { return found; }
    Group group;
    const size_t sampled=contiguous?source_colors.size():result.source.size();
    if(sampled>=max_source)return -1;
    const auto first_copies=duplicates(first);
    if(pp06&&first_copies.size()==0){
      if(groups.size()>=size_t(std::numeric_limits<int>::max()))return -1;
      RGBA rgba;
      if(!sample(first,rgba))return -1;
      for(float c:rgba)if(!std::isfinite(c))return -1;
      group.root=first;
      group.source_offset=source_colors.size();
      for(int c=0;c<4;++c)group.mean[c]+=rgba[c];
      const auto f=influence.find(first);
      group.factor=std::min(1.0f,f==influence.end()?0.0f:f->second);
      if(hidden(first))group.protect();
      if(contiguous)source_colors.push_back(rgba);else result.source.emplace(first,rgba);
      const int id=int(groups.size());
      owner_put(first,id);
      groups.push_back(std::move(group));return id;
    }
    std::vector<int> local_members;
    auto &members=pp06?member_scratch:local_members;
    members.clear();members.push_back(first);
    group.source_offset=source_colors.size();
    /* CCG duplicate fans are small. Close transitively, then sort so arithmetic
     * uses the same physical-index order as the full-mesh reference. */
    for (size_t k=0;k<members.size();k++) {
      const auto copies=k==0?first_copies:duplicates(members[k]);
      for (const int copy:copies) {
        if (std::find(members.begin(),members.end(),copy)==members.end()) {
          if(members.size()>=max_source-sampled)return -1;
          members.push_back(copy);
        }
      }
    }
    std::sort(members.begin(),members.end());
    for (const int i:members) {
      if (owner_get(i)>=0) { return -1; } /* Inconsistent duplicate relation. */
      if ((contiguous?source_colors.size():result.source.size())>=max_source) { return -1; }
      RGBA rgba;
      if (!sample(i,rgba)) { return -1; }
      for (int c=0;c<4;c++) {
        if (!std::isfinite(rgba[c])) { return -1; }
        group.mean[c]+=rgba[c];
        if(!std::isfinite(group.mean[c]))return -1;
      }
      if(contiguous)source_colors.push_back(rgba);else result.source.emplace(i,rgba);
      const auto f=influence.find(i);
      group.factor=std::min(group.factor,f==influence.end()?0.0f:f->second);
      if(hidden(i))group.protect();
    }
    for (int c=0;c<4;c++) { group.mean[c]/=float(members.size()); }
    if(groups.size()>=size_t(std::numeric_limits<int>::max()))return -1;
    const int id=int(groups.size());
    for (const int i:members) { owner_put(i,id); }
    group.root=members.front();
    if(members.size()>size_t(std::numeric_limits<int>::max()))return -1;
    group.member_count=group.protected_sample()?-int(members.size()):int(members.size());
    if(members.size()>1){
      if(member_pool.size()>size_t(std::numeric_limits<int>::max())-members.size())return -1;
      group.member_offset=int(member_pool.size());
      if(member_pool.capacity()==0)member_pool.reserve(std::min<size_t>(max_source,std::max<size_t>(members.size(),std::min<size_t>(4096,influence.size()/16+8))));
      member_pool.insert(member_pool.end(),members.begin(),members.end());
    }
    groups.push_back(std::move(group));return id;
  };
  std::vector<int> active;
  active.reserve(influence.size());
  for (const auto &entry:influence) { if (entry.second>0) { active.push_back(entry.first); } }
  std::sort(active.begin(),active.end());
  std::vector<int> candidates;
  candidates.reserve(active.size());
  for (const int i:active) {
    const int id=get_group(i);if (id<0) { return false; }
    if (groups[id].root==i && groups[id].factor>0 && !groups[id].protected_sample()) {
      candidates.push_back(id);
    }
  }
  const char *adj_env=std::getenv("BLENDER_PP_REUSE_ADJACENCY_V01");
  const bool reuse=adj_env&&std::strcmp(adj_env,"1")==0;
  std::vector<int> adjacent_scratch;
  /* Emit the old value alongside each changed sample, avoiding a second
   * traversal of all source groups in the native changed-only route. */
  auto emit=[&](int i,const RGBA &before,const RGBA &after){
    if(compact_delta){RGBA d;for(int c=0;c<4;++c)d[c]=after[c]-before[c];result.compact_deltas.emplace_back(i,d);return;}
    if(emit_delta_stream){result.delta_stream.emplace_back(i,PaintWrite{before,after});return;}
    result.writes.emplace(i,after);
    if(contiguous&&changed_source_only)result.source.emplace(i,before);
  };
  const char *ring_env=std::getenv("BLENDER_PP07_AUDIT_RING_V01");
  const bool unique_first=ring_env&&std::strcmp(ring_env,"1")==0;
  /* PP08H: physical adjacency depends only on this immutable dab topology.
   * Cache small fans by physical root, not group id. Large fans still use
   * the original query. The serial builder owns this bounded cache. */
  struct NeighborSlot { int root=-1; size_t count=0; std::array<int,16> values{}; };
  constexpr size_t neighbor_slots=2048;
  std::vector<NeighborSlot> neighbor_cache;
  if(cache_neighbors&&two_ring)neighbor_cache.resize(neighbor_slots);
  auto visit_neighbors=[&](int root,const auto &visit)->bool {
    if(neighbor_cache.empty()){
      for(int p:neighbors(root))if(!visit(p))return false;
      return true;
    }
    const size_t slot=(uint32_t(root)*2654435761u)>>(32-11);
    auto &entry=neighbor_cache[slot];
    if(root>=0&&entry.root==root){
      ++result.pp08h_neighbor_hits;
      for(size_t k=0;k<entry.count;++k)if(!visit(entry.values[k]))return false;
      return true;
    }
    ++result.pp08h_neighbor_misses;
    const auto list=neighbors(root);
    if(root>=0&&list.size()<=entry.values.size()){
      entry.root=root;entry.count=size_t(list.size());
      size_t k=0;for(int p:list)entry.values[k++]=p;
    }
    for(int p:list)if(!visit(p))return false;
    return true;
  };
  auto adjacency=[&](int id,std::vector<int> &adjacent)->bool {
    const int root=groups[id].root;
    adjacent.clear();
    if(!visit_neighbors(root,[&](int n){
      const int other=get_group(n);if(other<0)return false;
      if(other!=id&&!groups[other].protected_sample())adjacent.push_back(other);
      return true;
    }))return false;
    if(two_ring){
      /* Repeated seam representatives must not expand the same ring twice.
       * Keep first-occurrence order for lazy group creation and final ordering. */
      if(unique_first){
        size_t used=0;
        for(const int other:adjacent){
          if(std::find(adjacent.begin(),adjacent.begin()+used,other)==adjacent.begin()+used)
            adjacent[used++]=other;
        }
        adjacent.resize(used);
      }
      const size_t first_ring_size=adjacent.size();
      for(size_t k=0;k<first_ring_size;++k){
        const int nroot=groups[adjacent[k]].root;
        if(!visit_neighbors(nroot,[&](int physical){
          const int other=get_group(physical);if(other<0)return false;
          if(other!=id&&!groups[other].protected_sample())adjacent.push_back(other);
          return true;
        }))return false;
      }
    }
    std::sort(adjacent.begin(),adjacent.end(),[&](int a,int b){return groups[a].root<groups[b].root;});
    adjacent.erase(std::unique(adjacent.begin(),adjacent.end()),adjacent.end());
    return true;
  };
  /* Graph construction and source sampling stay serial. Only reduction over
   * fully resolved immutable groups is parallel, with one Weight copy per
   * candidate and deterministic serial emission. */
  auto reduce=[&](int id,const int *adjacent,size_t count,Weight &local_weight,RGBA &out)->int {
    if(!count)return 0;
    const int root=groups[id].root;
    double sum[3]={0,0,0},total_weight=0;
    for(size_t k=0;k<count;++k){
      const int n=adjacent[k];
      const double w=local_weight(root,groups[n].root);
      if(!std::isfinite(w)||w<0)return -1;
      total_weight+=w;
      for(int c=0;c<3;++c)sum[c]+=double(groups[n].mean[c])*w;
    }
    if(!std::isfinite(total_weight))return -1;
    if(total_weight<=0)return 0;
    out=groups[id].mean;
    for(int c=0;c<3;++c){
      const double value=double(out[c])*(1.0-double(groups[id].factor))+
          sum[c]/total_weight*double(groups[id].factor);
      out[c]=float(value);
      if(!std::isfinite(value)||!std::isfinite(out[c]))return -1;
    }
    return 1;
  };
  auto emit_reduction=[&](int id,const RGBA &out){
    for(size_t k=0;k<groups[id].count();++k){
      const int i=member_at(groups[id],k);
      const auto &before=contiguous?source_colors[groups[id].source_offset+k]:result.source.at(i);
      if(out[0]!=before[0]||out[1]!=before[1]||out[2]!=before[2]){
        RGBA value=out;value[3]=before[3];emit(i,before,value);
      }
    }
  };
  if(execute&&!transform&&contiguous&&emit_delta_stream&&candidates.size()>=4096){
    struct Job { int id;size_t begin,end;RGBA out{};int status=0; };
    std::vector<Job> jobs;
    std::vector<int> edges;
    jobs.reserve(4096);
    edges.reserve(4096*16);
    auto flush=[&]()->bool{
      if(jobs.empty())return true;
      execute(jobs.size(),[&](size_t k){
        auto &job=jobs[k];
        Weight local_weight=weight;
        const int *data=job.begin==job.end?nullptr:edges.data()+job.begin;
        job.status=reduce(job.id,data,job.end-job.begin,local_weight,job.out);
      });
      ++result.parallel_batches;
      for(const auto &job:jobs){
        if(job.status<0)return false;
        if(job.status>0)emit_reduction(job.id,job.out);
      }
      jobs.clear();edges.clear();return true;
    };
    for(const int id:candidates){
      if(!adjacency(id,adjacent_scratch))return false;
      if(jobs.size()>=4096||(!jobs.empty()&&edges.size()+adjacent_scratch.size()>262144)){
        if(!flush())return false;
      }
      if(adjacent_scratch.size()>262144){
        RGBA out;const int status=reduce(id,adjacent_scratch.data(),adjacent_scratch.size(),weight,out);
        if(status<0)return false;
        if(status>0)emit_reduction(id,out);
        continue;
      }
      const size_t begin=edges.size();
      edges.insert(edges.end(),adjacent_scratch.begin(),adjacent_scratch.end());
      jobs.push_back({id,begin,edges.size()});
    }
    if(!flush())return false;
  }
  else for(const int id:candidates){
    const int root=groups[id].root;
    if(transform){
      RGBA out;
      if(!transform(root,groups[id].mean,groups[id].factor,out))return false;
      for(int c=0;c<4;++c)if(!std::isfinite(out[c]))return false;
      for(size_t k=0;k<groups[id].count();++k){
        const int i=member_at(groups[id],k);
        const auto &before=contiguous?source_colors[groups[id].source_offset+k]:result.source.at(i);
        if(out!=before)emit(i,before,out);
      }
      continue;
    }
    std::vector<int> local_adjacent;
    auto &adjacent=reuse?adjacent_scratch:local_adjacent;
    if(!adjacency(id,adjacent))return false;
    RGBA out;
    const int status=reduce(id,adjacent.data(),adjacent.size(),weight,out);
    if(status<0)return false;
    if(status>0)emit_reduction(id,out);
  }
  result.sampled_count=contiguous?source_colors.size():result.source.size();
  if(contiguous&&!changed_source_only){
    result.source.reserve(source_colors.size());
    for(const auto &group:groups){
      for(size_t k=0;k<group.count();++k){
        const int i=member_at(group,k);
        result.source.emplace(i,source_colors[group.source_offset+k]);
      }
    }
  }
  result.groups=groups.size();return true;
}
}
