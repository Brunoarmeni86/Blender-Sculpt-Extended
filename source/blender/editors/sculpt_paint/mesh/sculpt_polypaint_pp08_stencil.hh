/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "sculpt_polypaint_local_v04.hh"

namespace blender::ed::sculpt_paint::color::pp08 {
using color_local_v04::RGBA;
using color_local_v04::Result;
using color_local_v04::GraphExecute;
struct Stats {
  size_t roots=0, residual=0, support_bound=0, batches=0, retained_bytes=0;
  size_t work_peak_bytes=0, work_waves=0;
  size_t stable_reuses=0,stable_grows=0,stable_evictions=0;
};
struct Options {
  bool cache=false;
  size_t wave_roots=0;
  bool incremental_delta_allocation=false;
  bool adaptive_wave=false;
  bool stable_wave_capacity=false;
};
struct Root { int index; float factor; };
struct Work { RGBA delta{}; int status=0; };
struct Scratch {
  std::vector<Root> roots;
  std::vector<Work> work;
};
/* Worker scratch has no live master pointers. Only the invoking thread
 * borrows it; the synchronous executor must join before returning. */
inline Scratch &scratch() { static thread_local Scratch value; return value; }

/* All four (Blur) or twelve (Smear) neighbors must be strict singleton
 * interiors. Hidden first-ring groups do not expand their second ring.
 * Read/validate hidden source too, as in the generic graph. */
template<class Sample,class Hidden,class Weight>
int reduce_root(int i,int side,float factor,bool two_ring,Sample &sample,Hidden &hidden,
                Weight &weight,RGBA &delta)
{
  RGBA before;
  if(!sample(i,before))return -1;
  for(float v:before)if(!std::isfinite(v))return -1;
  if(hidden(i))return 0;
  const int first[4]={i-side,i-1,i+1,i+side};
  std::array<RGBA,4> first_colors{};
  bool visible[4]{};
  auto load=[&](int p,RGBA &mean)->bool{
    RGBA value;
    if(!sample(p,value))return false;
    for(int c=0;c<4;++c){
      if(!std::isfinite(value[c]))return false;
      /* Preserve PP06 singleton mean, including signed zero. */
      mean[c]=0.f;mean[c]+=value[c];
    }
    return true;
  };
  for(int k=0;k<4;++k){
    if(!load(first[k],first_colors[k]))return -1;
    visible[k]=!hidden(first[k]);
  }
  double sum[3]={0,0,0},total=0;
  auto accumulate=[&](int p,const RGBA &mean)->bool{
    const double w=weight(i,p);
    if(!std::isfinite(w)||w<0)return false;
    total+=w;
    for(int c=0;c<3;++c)sum[c]+=double(mean[c])*w;
    return true;
  };
  auto extra=[&](int p,bool reachable)->bool{
    if(!reachable)return true;
    RGBA mean;
    if(!load(p,mean))return false;
    return hidden(p)||accumulate(p,mean);
  };
  auto one=[&](int k){return !visible[k]||accumulate(first[k],first_colors[k]);};
  /* Physical index order matches the sorted generic representative list.
   * For side >= 7 the following sequence is strictly increasing. */
  if(two_ring){
    if(!extra(i-2*side,visible[0]) ||
       !extra(i-side-1,visible[0]||visible[1]) || !one(0) ||
       !extra(i-side+1,visible[0]||visible[2]) ||
       !extra(i-2,visible[1]) || !one(1) || !one(2) ||
       !extra(i+2,visible[2]) ||
       !extra(i+side-1,visible[1]||visible[3]) || !one(3) ||
       !extra(i+side+1,visible[2]||visible[3]) ||
       !extra(i+2*side,visible[3]))return -1;
  }else{
    for(int k=0;k<4;++k)if(!one(k))return -1;
  }
  if(!std::isfinite(total))return -1;
  if(total<=0)return 0;
  RGBA out{};
  for(int c=0;c<3;++c){
    out[c]+=before[c];
    const double value=double(out[c])*(1.0-double(factor))+
        sum[c]/total*double(factor);
    out[c]=float(value);
    if(!std::isfinite(value)||!std::isfinite(out[c]))return -1;
  }
  if(out[0]==before[0]&&out[1]==before[1]&&out[2]==before[2])return 0;
  out[3]=before[3];
  for(int c=0;c<4;++c){
    delta[c]=out[c]-before[c];
    if(!std::isfinite(delta[c]))return -1;
  }
  return 1;
}

/* Return false to request the original complete dab; never publish partial
 * results. The source bound intentionally double-counts overlap with the
 * residual graph. This is conservative, not a unique-sample count.
 * Resident/DirectSample/Hidden/Weight must be safe for immutable reads. */
template<class Influence,class Resident,class DirectSample,class Sample,class Duplicates,class Neighbors,
         class Hidden,class Weight>
bool calculate(const Influence &influence,int side,int grids,
               Resident resident,DirectSample direct_sample,Sample sample,Duplicates duplicates,
               Neighbors neighbors,Hidden hidden,Weight weight,bool two_ring,
               size_t max_source,Result &result,Stats &stats,const GraphExecute &execute,
               bool retain=true,const GraphExecute &residual_execute={},bool gi=false,
               const Options *override_options=nullptr)
{
  const Options options=override_options?*override_options:Options{gi,gi?size_t(8192):size_t(0),gi};
  result=Result{};stats=Stats{};
  if(options.wave_roots && options.wave_roots<1024)return false;
  const int margin=two_ring?3:2;
  if(!execute||side<2*margin+1||side>46340||grids<=0||
     size_t(grids)>size_t(std::numeric_limits<int>::max())/size_t(side*side)||
     influence.size()>max_source)return false;
  const int area=side*side,total=grids*area;
  Scratch local;
  if(retain){
    local.roots.swap(scratch().roots);local.work.swap(scratch().work);
  }
  local.roots.clear();local.work.clear();
  struct Return {
    Scratch &local;Stats &stats;bool retain;
    ~Return(){
      if(!retain)return;
      /* Separate caps, including allocator capacity rather than logical size. */
      constexpr size_t cap=4ull*1024*1024;
      auto &saved=scratch();
      local.roots.clear();local.work.clear();
      if(local.roots.capacity()<=cap/sizeof(Root))local.roots.swap(saved.roots);
      if(local.work.capacity()<=cap/sizeof(Work))local.work.swap(saved.work);
      stats.retained_bytes=saved.roots.capacity()*sizeof(Root)+saved.work.capacity()*sizeof(Work);
    }
  } returned{local,stats,retain};
  std::unordered_map<int,float> residual;
  residual.max_load_factor(.7f);
  for(const auto &entry:influence){
    const int i=entry.first;
    if(i<0||i>=total||!std::isfinite(entry.second))return false;
    if(entry.second<=0)continue;
    const int p=i%area,x=p%side,y=p/side;
    if(x>=margin&&y>=margin&&x<side-margin&&y<side-margin&&resident(i/area)){
      local.roots.push_back({i,std::min(1.f,entry.second)});
    }else{
      if(!residual.emplace(i,entry.second).second)return false;
    }
  }
  if(local.roots.empty())return false;
  const auto less=[](const Root &a,const Root &b){return a.index<b.index;};
  if(!std::is_sorted(local.roots.begin(),local.roots.end(),less))std::sort(local.roots.begin(),local.roots.end(),less);
  if(std::adjacent_find(local.roots.begin(),local.roots.end(),[](const Root &a,const Root &b){return a.index==b.index;})!=local.roots.end())return false;
  /* One rectangular support bound per touched grid. No full-mesh allocation.
   * Read only the halo that the original graph would actually visit. */
  struct Block { size_t begin,end; };
  std::vector<Block> blocks;
  const int radius=margin-1;
  for(size_t begin=0;begin<local.roots.size();){
    size_t end=begin;
    const int g=local.roots[begin].index/area;
    int x0=side-1,y0=side-1,x1=0,y1=0;
    while(end<local.roots.size()&&local.roots[end].index/area==g){
      const int p=local.roots[end].index%area,x=p%side,y=p/side;
      x0=std::min(x0,x);y0=std::min(y0,y);x1=std::max(x1,x);y1=std::max(y1,y);++end;
    }
    const size_t bound=size_t(x1-x0+1+2*radius)*size_t(y1-y0+1+2*radius);
    if(bound>max_source-stats.support_bound)return false;
    stats.support_bound+=bound;
    for(size_t k=begin;k<end;){
      const size_t next=k+std::min<size_t>(1024,end-k);
      blocks.push_back({k,next});k=next;
    }
    begin=end;
  }
  if(residual.size()>max_source-stats.support_bound)return false;
  /* Generic residual source resolution stays serial, with its existing
   * optional parallel reduction. Removing strict singleton roots from the
   * influence map cannot affect neighbor means or seam minimum factors. */
  Result rest;
  if(!color_local_v04::calculate(residual,sample,duplicates,neighbors,hidden,rest,
                                  weight,two_ring,max_source-stats.support_bound,{},true,true,true,
                                  two_ring?residual_execute:GraphExecute{},options.cache))return false;
  /* PP08I: bounded waves of <= 8192 roots; keep all outputs private until
   * every wave succeeds. The entire dab still reads the immutable master. */
  /* Adaptive waves scale with the actual dab and available source-work bound.
   * This caps only Work storage; it is not a process memory budget. */
  const size_t wave_roots=options.adaptive_wave?
      std::min<size_t>(131072,std::max<size_t>(1024,
          std::min(local.roots.size(),max_source/8))):options.wave_roots;
  /* PP10: keep a bounded high-water capacity across variable-sized adaptive
   * dabs. The execution wave size remains unchanged. Round reservations up
   * to powers of two to avoid allocation churn when the brush moves. */
  if(wave_roots&&options.adaptive_wave&&options.stable_wave_capacity){
    constexpr size_t hard_cap=131072;
    if(local.work.capacity()>hard_cap){std::vector<Work>().swap(local.work);++stats.stable_evictions;}
    const size_t needed=std::min(wave_roots,local.roots.size());
    size_t reservation=1024;
    while(reservation<needed)reservation*=2;
    if(local.work.capacity()<needed){local.work.reserve(reservation);++stats.stable_grows;}
    else ++stats.stable_reuses;
  }else{
    if(wave_roots&&local.work.capacity()>wave_roots)std::vector<Work>().swap(local.work);
    if(wave_roots)local.work.reserve(std::min(wave_roots,local.roots.size()));
  }
  for(size_t begin=0;begin<blocks.size();){
    size_t end=begin+1;
    const size_t first=blocks[begin].begin;
    while(end<blocks.size()&&(!wave_roots||blocks[end].end-first<=wave_roots))++end;
    const size_t count=blocks[end-1].end-first;
    local.work.resize(count);
    stats.work_peak_bytes=std::max(stats.work_peak_bytes,local.work.capacity()*sizeof(Work));
    ++stats.work_waves;
    execute(end-begin,[&](size_t k){
      const auto block=blocks[begin+k];
      auto worker_sample=direct_sample;auto worker_hidden=hidden;auto worker_weight=weight;
      for(size_t j=block.begin;j<block.end;++j){
        const auto &root=local.roots[j];auto &out=local.work[j-first];
        out.status=reduce_root(root.index,side,root.factor,two_ring,worker_sample,worker_hidden,
                               worker_weight,out.delta);
      }
    });
    for(const auto &w:local.work)if(w.status<0)return false;
    /* Do not reserve space for unchanged roots. Preserve residual-then-root
     * emission order and avoid keeping a second all-roots work vector. */
    if(!options.incremental_delta_allocation)rest.compact_deltas.reserve(rest.compact_deltas.size()+count);
    for(size_t k=0;k<count;++k)if(local.work[k].status>0)
      rest.compact_deltas.emplace_back(local.roots[first+k].index,local.work[k].delta);
    begin=end;
  }
  result=std::move(rest);
  result.sampled_count+=stats.support_bound;
  /* groups is an estimate on this route, not a unique group count. */
  result.groups+=stats.support_bound;
  stats.roots=local.roots.size();stats.residual=residual.size();stats.batches=blocks.size();
  return true;
}
}
