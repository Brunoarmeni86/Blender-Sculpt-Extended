// SPDX-License-Identifier: GPL-2.0-or-later
// Detached E05-D: reusable normalized templates, bounded payload and local invalidation.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <vector>
using U=uint64_t;
using I=uint32_t;
struct P { I x,y; bool operator==(const P&)const=default; };
struct Template { I cells; std::vector<P> sites; std::vector<I> indices; };
void check(bool b){if(!b)std::abort();}
// All template coordinates normalized to lod, or lod+1 when a seam needs midpoints.
// Output winding follows native CCG. No full-resolution lookup array.
std::unique_ptr<Template> build(int lod,unsigned mask,U scratch_cap,U payload_cap) {
  if(lod<0||lod>12||mask>15||(lod==12&&mask))return {};
  I n=1u<<lod,s=mask?2:1,N=n*s;
  U sides=0;for(unsigned i=0;i<4;i++)sides+=(mask>>i)&1u;
  U affected=n==1?U(mask!=0):U(n)*sides;
  if(n>1)for(unsigned i=0;i<4;i++)if((mask&(1u<<i))&&(mask&(1u<<((i+1)%4))))--affected;
  U verts=U(n+1)*(n+1)+U(n)*sides+affected;
  U idx=3*(2*U(n)*n+2*affected+U(n)*sides);
  U slots=U(N+1)*(N+1);
  if(slots>scratch_cap/sizeof(I)||verts>UINT32_MAX||idx>UINT32_MAX||
     verts>payload_cap/sizeof(P)||idx>(payload_cap-verts*sizeof(P))/sizeof(I))return {};
  try {
    auto t=std::make_unique<Template>();t->cells=N;
    t->sites.reserve(verts);t->indices.reserve(idx);
    // Account actual vector capacities; limits are payload only, not allocator overhead.
    if(t->sites.capacity()*sizeof(P)+t->indices.capacity()*sizeof(I)>payload_cap)return {};
    std::vector<I> lookup(slots,UINT32_MAX);
    if(lookup.capacity()>scratch_cap/sizeof(I))return {};
    auto id=[&](P p){auto &v=lookup[U(p.y)*(N+1)+p.x];if(v==UINT32_MAX){v=I(t->sites.size());t->sites.push_back(p);}return v;};
    auto tri=[&](P a,P b,P c){t->indices.push_back(id(a));t->indices.push_back(id(c));t->indices.push_back(id(b));};
    for(I j=0;j<n;j++)for(I i=0;i<n;i++) {
      I x=i*s,y=j*s;P a{x,y},b{x+s,y},c{x+s,y+s},d{x,y+s};
      std::array<P,8> r{};I k=0;
      r[k++]=a;if(j==0&&(mask&1))r[k++]={x+s/2,y};
      r[k++]=b;if(i==n-1&&(mask&2))r[k++]={x+s,y+s/2};
      r[k++]=c;if(j==n-1&&(mask&4))r[k++]={x+s/2,y+s};
      r[k++]=d;if(i==0&&(mask&8))r[k++]={x,y+s/2};
      if(k==4){tri(a,b,c);tri(a,c,d);}else for(I z=0;z<k;z++)tri({x+s/2,y+s/2},r[z],r[(z+1)%k]);
    }
    if(t->sites.size()!=verts||t->indices.size()!=idx)return {};
    return t;
  }catch(const std::bad_alloc&){return {};}
}
U bytes(const Template& t){return t.sites.capacity()*sizeof(P)+t.indices.capacity()*sizeof(I);}
// Fixed table, no eviction: pointers remain valid for the cache lifetime.
class Cache {
  std::array<std::unique_ptr<Template>,13*16> entries_{};
  U limit_,used_=0;
public:
  explicit Cache(U limit):limit_(limit){}
  U used()const{return used_;}
  const Template* get(int full,int lod,unsigned mask,U scratch){
    if(full<0||full>12||lod<0||lod>full||mask>15||(mask&&lod==full))return nullptr;
    auto &p=entries_[lod*16+mask];if(p)return p.get();
    auto t=build(lod,mask,scratch,limit_-used_);if(!t)return nullptr;
    used_+=bytes(*t);p=std::move(t);return p.get();
  }
};
// Compute full-resolution source sample address from immutable normalized template.
bool source(const Template&t,U grid,int full,I local,U &out){
  if(full<0||full>12||local>=t.sites.size()||!t.cells)return false;
  U N=U(1)<<full;if(N%t.cells)return false;
  U side=N+1,area=side*side;if(grid>(UINT64_MAX-(area-1))/area)return false;
  auto p=t.sites[local];U step=N/t.cells;out=grid*area+U(p.y)*step*side+U(p.x)*step;return true;
}
// Caller supplies complete dirty geometry set and cached, validated topology.
// One hop only for incident seam validation, NOT a proof of writer/normal closure.
using Adj=std::vector<std::array<int,4>>;
bool dirty_links(const Adj&adj,const std::vector<int>&dirty,U cap,std::vector<int>&out){
  if(dirty.size()>cap/5)return false;
  std::vector<int> next;
  try{next.reserve(dirty.size()*5);for(int a:dirty){
    if(a<0||size_t(a)>=adj.size())return false;
    next.push_back(a);for(int b:adj[a]){if(b< -1||(b>=0&&size_t(b)>=adj.size()))return false;if(b>=0)next.push_back(b);}
  }}catch(const std::bad_alloc&){return false;}
  std::sort(next.begin(),next.end());next.erase(std::unique(next.begin(),next.end()),next.end());out.swap(next);return true;
}
// Independent ordered remap using a tree: same triangle stream, no dense lookup.
void oracle(const Template&t){
  std::map<U,I> seen;I n=0;int64_t area=0;
  for(size_t k=0;k<t.indices.size();k+=3){
    std::array<P,3> tri{};for(int j=0;j<3;j++){
      I v=t.indices[k+j];check(v<t.sites.size());P p=t.sites[v];check(p.x<=t.cells&&p.y<=t.cells);tri[j]=p;
      auto [it,inserted]=seen.emplace(U(p.y)*(t.cells+1)+p.x,n);if(inserted)++n;check(it->second==v);
    }
    auto a=tri[0],b=tri[1],c=tri[2];auto x=(int64_t(b.x)-a.x)*(int64_t(c.y)-a.y)-(int64_t(b.y)-a.y)*(int64_t(c.x)-a.x);check(x<0);area-=x;
  }check(n==t.sites.size()&&area==2*int64_t(t.cells)*t.cells);
}
int main(){
  Cache cache(64ull<<20);int cases=0;
  for(int l=0;l<=7;l++)for(unsigned m=0;m<16;m++){
    auto t=cache.get(l+1,l,m,64ull<<20);check(t);oracle(*t);U used=cache.used();
    check(cache.get(l+2,l,m,0)==t&&cache.used()==used);
    U src=0;for(I i=0;i<t->sites.size();i++){
      check(source(*t,300000000,l+2,i,src));U side=(1ull<<(l+2))+1,step=(side-1)/t->cells;auto p=t->sites[i];
      check(src==300000000ull*side*side+p.y*step*side+p.x*step);
    }check(!source(*t,UINT64_MAX,l+2,0,src));++cases;
  }
  Cache tiny(1);check(!tiny.get(6,5,15,1ull<<20)&&tiny.used()==0);
  check(!build(7,15,1,1ull<<30));check(!cache.get(4,4,1,1ull<<20));
  Adj adj(100000,std::array<int,4>{-1,-1,-1,-1});
  for(int i=0;i<99999;i++){adj[i][0]=i+1;adj[i+1][1]=i;}
  for(int i=1;i<2001;i++){std::vector<int> out;check(dirty_links(adj,{i,i},10,out));check(out==std::vector<int>({i-1,i,i+1}));check(!dirty_links(adj,{i,-1},10,out));check(out==std::vector<int>({i-1,i,i+1}));}
  auto t=cache.get(8,6,15,0);check(t);volatile U sum=0;
  auto start=std::chrono::steady_clock::now();for(int i=0;i<200;i++){auto fresh=build(6,15,64ull<<20,64ull<<20);check(bool(fresh));sum=sum+fresh->indices.size();}
  auto mid=std::chrono::steady_clock::now();for(int i=0;i<200;i++){auto hit=cache.get(8,6,15,0);check(hit);sum=sum+hit->indices.size();}
  auto end=std::chrono::steady_clock::now();std::cout<<"PASS "<<cases<<" templates, 2000 local closures; payload "<<cache.used()<<" bytes; rebuild_ms "<<std::chrono::duration<double,std::milli>(mid-start).count()<<" hit_ms "<<std::chrono::duration<double,std::milli>(end-mid).count()<<" checksum "<<sum<<'\n';
}
