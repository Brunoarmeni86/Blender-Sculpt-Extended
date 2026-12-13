// SPDX-License-Identifier: GPL-2.0-or-later
// Detached EXTREME E05/E06 reference; no CCG, GPU or master mutation.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <compare>
#include <new>
#include <optional>
#include <utility>
#include <vector>
using U = uint64_t;
using I = uint32_t;
constexpr U MAX = std::numeric_limits<U>::max();
struct Span { U page; I offset, count; };
// Logical half-open sample interval, one fixed-stride attribute at a time.
// Refuse unrepresentable endpoints and excessive descriptor counts before allocating.
std::optional<std::vector<Span>> split(U first, U count, U stride, U byte_limit, U max_spans)
{
  if (!stride || count > MAX-first) return {};
  U cap = std::min<U>(byte_limit/stride, std::numeric_limits<I>::max());
  if (!cap) return {};
  U pieces = count ? 1 + ((first+count-1)/cap-first/cap) : 0;
  if (pieces > max_spans || pieces > std::vector<Span>().max_size()) return {};
  std::vector<Span> out;
  try {
    out.reserve(size_t(pieces));
    while (count) {
      U off = first%cap, n = std::min(count,cap-off);
      out.push_back({first/cap,I(off),I(n)});
      first += n; count -= n;
    }
  } catch (const std::bad_alloc &) { return {}; }
  return out;
}
struct P { int x,y; auto operator<=>(const P &) const = default; };
using Tri = std::array<P,3>;
using Edge = std::pair<P,P>;
Edge edge(P a,P b) { return std::minmax(a,b); }
int64_t area(Tri t) {
  return int64_t(t[1].x-t[0].x)*(t[2].y-t[0].y)-int64_t(t[1].y-t[0].y)*(t[2].x-t[0].x);
}
// Edge bits bottom/right/top/left. A set bit means its neighbor is exactly
// one level finer. Coordinates reference existing full-resolution lattice sites.
// Only affected boundary cells use center fans; no skirts or invented vertices.
std::optional<std::vector<Tri>> patch(int full,int lod,unsigned mask,U cap)
{
  if (full<0 || full>12 || lod<0 || lod>full || mask>15 || (mask && lod==full)) return {};
  int n=1<<lod, step=1<<(full-lod);
  unsigned sides=0; for(unsigned b=0;b<4;b++) sides+=(mask>>b)&1u;
  // Exact triangle count: each affected cell adds two fan triangles,
  // plus one triangle per inserted boundary midpoint.
  U affected=0;
  if(n==1) affected=mask?1:0;
  else {
    affected=U(n)*sides;
    for(unsigned b=0;b<4;b++) if((mask&(1u<<b))&&(mask&(1u<<((b+1)%4)))) --affected;
  }
  U required=2*U(n)*n+2*affected+U(n)*sides;
  if(required>cap||required>std::vector<Tri>().max_size()) return {};
  std::vector<Tri> out;
  try {
    out.reserve(size_t(required));
    for (int j=0;j<n;j++) for(int i=0;i<n;i++) {
      int x=i*step,y=j*step,s=step;
      P a{x,y},b{x+s,y},c{x+s,y+s},d{x,y+s};
      std::array<P,8> ring{}; int k=0;
      ring[k++]=a; if(j==0 && (mask&1)) ring[k++]={x+s/2,y};
      ring[k++]=b; if(i==n-1 && (mask&2)) ring[k++]={x+s,y+s/2};
      ring[k++]=c; if(j==n-1 && (mask&4)) ring[k++]={x+s/2,y+s};
      ring[k++]=d; if(i==0 && (mask&8)) ring[k++]={x,y+s/2};
      if(k==4) { out.push_back({a,b,c}); out.push_back({a,c,d}); }
      else { P m{x+s/2,y+s/2}; for(int z=0;z<k;z++) out.push_back({m,ring[z],ring[(z+1)%k]}); }
    }
  } catch (const std::bad_alloc &) { return {}; }
  if(out.size()!=required) return {};
  return out;
}
void check(bool b) { if(!b) { std::cerr<<"FAIL\n"; std::abort(); } }
// Independent planar topology oracle: all interior edges paired in opposite
// directions, boundary exactly matches requested segments, positive area.
std::array<std::vector<int>,4> verify(const std::vector<Tri>& t,int full,int lod,unsigned mask)
{
  const int N=1<<full;
  std::map<Edge,std::pair<int,int>> incidence;
  int64_t total=0;
  for(auto tri:t) {
    auto a=area(tri); check(a>0); total+=a;
    for(auto p:tri) check(p.x>=0&&p.x<=N&&p.y>=0&&p.y<=N);
    for(int k=0;k<3;k++) { auto p=tri[k],q=tri[(k+1)%3]; auto &v=incidence[edge(p,q)]; ++v.first; v.second+=(p<q?1:-1); }
  }
  check(total==2*int64_t(N)*N);
  std::array<std::vector<int>,4> cuts;
  for(auto [e,v]:incidence) {
    auto [a,b]=e;
    int side=a.y==0&&b.y==0?0:a.x==N&&b.x==N?1:a.y==N&&b.y==N?2:a.x==0&&b.x==0?3:-1;
    if(side<0) { check(v.first==2&&v.second==0); continue; }
    check(v.first==1);
    int s=(side%2)?a.y:a.x, z=(side%2)?b.y:b.x;
    int step=N>>(lod+int((mask>>side)&1u));
    check(z-s==step&&s%step==0); cuts[side].push_back(s);
  }
  for(unsigned side=0;side<4;side++) {
    auto &v=cuts[side]; std::sort(v.begin(),v.end());
    int step=N>>(lod+int((mask>>side)&1u));
    check(v.size()==size_t(N/step));
    for(size_t i=0;i<v.size();i++) check(v[i]==int(i)*step);
  }
  return cuts;
}
int main() {
  constexpr U B=1ull<<30;
  check(!split(MAX-2,3,12,B,100)); check(!split(0,1,0,B,100));
  check(!split(0,1,12,11,100)); check(!split(0,1000,1,1,999));
  auto empty=split(MAX,0,12,B,0); check(empty&&empty->empty());
  U seed=1234567;
  for(int k=0;k<5000;k++) {
    seed=seed*6364136223846793005ull+1;
    U first=seed>>1, count=(seed>>32)%100000+1, stride=1+seed%32, bytes=1000000+seed%1000000;
    auto p=split(first,count,stride,bytes,100); check(bool(p));
    U capacity=std::min<U>(bytes/stride,std::numeric_limits<I>::max()), cursor=first;
    for(auto a:*p) { check(a.count&&U(a.offset)+a.count<=capacity); check(a.page*capacity+a.offset==cursor); cursor+=a.count; }
    check(cursor==first+count);
  }
  auto large=split((1ull<<53)+3,1ull<<32,1,MAX,4); check(large&&large->size()>=2);
  int patches=0,pairs=0;
  for(int full=0;full<=6;full++) for(int lod=0;lod<=full;lod++) for(unsigned mask=0;mask<16;mask++) {
    auto p=patch(full,lod,mask,1000000);
    if(mask&&full==lod) { check(!p); continue; }
    check(bool(p)); check(!patch(full,lod,mask,p->size()-1));
    check(patch(full,lod,mask,p->size())->size()==p->size());
    auto cuts=verify(*p,full,lod,mask); ++patches;
    // Every edge orientation and reversal compared to its finer/same-level neighbor.
    for(unsigned a=0;a<4;a++) for(unsigned b=0;b<4;b++) {
      int neighbor=lod+int((mask>>a)&1u), N=1<<full, step=N>>neighbor;
      auto q=patch(full,neighbor,0,1000000); check(bool(q));
      auto other=verify(*q,full,neighbor,0)[b]; check(cuts[a]==other);
      for(auto &x:other) x=N-x-step;
      std::sort(other.begin(),other.end()); check(cuts[a]==other); pairs+=2;
    }
  }
  check(!patch(12,12,0,100)); check(!patch(6,7,0,100)); check(!patch(6,5,16,100));
  std::cout<<"PASS: 5000 range scenarios, "<<patches<<" patches, "<<pairs<<" edge comparisons\n";
}
