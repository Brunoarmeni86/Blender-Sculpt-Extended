// SPDX-License-Identifier: GPL-2.0-or-later
// Detached CCG-shaped adapter. Native source lease and manifold admission required.
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>
namespace extreme_ccg {
using U=uint64_t;
struct Coord { int grid_index,x,y; };
struct Side { int grid,side; bool reverse; };
struct Link { int a,sa,b,sb; bool reverse; };
struct Graph { std::vector<Link> links; };
// Side numbering follows the E05 reference: y=0,x=N,y=N,x=0.
Coord point(int g,int side,int t,int N) {
  switch(side) { case 0:return {g,t,0}; case 1:return {g,N,t};
    case 2:return {g,t,N}; default:return {g,0,t}; }
}
// Native boundary_coords contain two complete half-edges, including both
// copies of their common midpoint. Each half is ordered by the coarse edge.
template<class Row> std::optional<Side> half(const Row &r,int start,int N,int grids) {
  const auto &a=r[start], &b=r[start+N];
  if(a.grid_index<0||a.grid_index>=grids||a.grid_index!=b.grid_index) return {};
  int side=-1,from=0,to=0;
  if(a.x==N&&b.x==N) {side=1;from=a.y;to=b.y;}
  else if(a.y==N&&b.y==N) {side=2;from=a.x;to=b.x;}
  if(side<0||!((from==0&&to==N)||(from==N&&to==0))) return {};
  for(int t=0;t<=N;t++) {
    auto p=point(a.grid_index,side,from==0?t:N-t,N); const auto &q=r[start+t];
    if(p.grid_index!=q.grid_index||p.x!=q.x||p.y!=q.y) return {};
  }
  return Side{a.grid_index,side,from!=0};
}
// CCG-compatible field names; instantiated against synthetic native-shaped
// fixtures here. Native caller holds topology lease and proves manifold vertex fans.
template<class CCG> std::optional<Graph> graph(const CCG &c) {
  if(c.grid_size<2||c.grid_size>4097||c.grids_num<1)return {};
  int N=c.grid_size-1, n=c.grids_num;
  if(N&(N-1))return {};
  Graph g; std::vector<std::array<bool,4>> used(size_t(n),std::array<bool,4>{});
  auto mark=[&](int a,int s){if(a<0||a>=n||used[a][s])return false;used[a][s]=true;return true;};
  int end=0;
  for(size_t f=0;f<size_t(c.faces.size());f++) {
    auto face=c.faces[f];
    if(face.start()!=end||face.size()<3||face.size()>n-end)return {};
    int first=face.start();end+=face.size();
    for(int a=first;a<end;a++) {int b=a+1==end?first:a+1;
      if(!mark(a,0)||!mark(b,3))return {};
      g.links.push_back({a,0,b,3,false});
    }
  }
  if(end!=n)return {};
  for(const auto &edge:c.adjacent_edges) {
    const auto &rows=edge.boundary_coords;
    if(rows.size()>2)return {}; // nonmanifold edge
    if(rows.size()==0)continue; // loose edge
    std::array<std::array<Side,2>,2> halves{};
    for(size_t r=0;r<size_t(rows.size());r++) {
      if(uint64_t(rows[r].size())!=uint64_t(2*(N+1)))return {};
      for(int h=0;h<2;h++) {
        auto s=half(rows[r],h*(N+1),N,n);
        if(!s||s->reverse!=(h==0)||!mark(s->grid,s->side))return {};
        halves[r][h]=*s;
      }
      if(halves[r][0].grid==halves[r][1].grid)return {};
    }
    if(rows.size()==2)for(int h=0;h<2;h++) {
      auto a=halves[0][h],b=halves[1][h];
      if(a.grid==b.grid)return {};
      g.links.push_back({a.grid,a.side,b.grid,b.side,a.reverse!=b.reverse});
    }
  }
  for(auto sides:used)for(bool s:sides)if(!s)return {};
  return g;
}
// Strict geometric seam gate for selected sample positions. Read-only; no
// welding or averaging. Caller supplies complete affected closure + revision.
template<class Read> bool seam(const Link &e,int N,int step,Read read) {
  if(step<1||N<1||N%step)return false;
  for(int t=0;t<=N;t+=step) {
    auto a=read(point(e.a,e.sa,t,N)),b=read(point(e.b,e.sb,e.reverse?N-t:t,N));
    for(int k=0;k<3;k++)if(!std::isfinite(a[k])||!std::isfinite(b[k])||a[k]!=b[k])return false;
  }
  return true;
}
using P=std::pair<int,int>;
using Tri=std::array<P,3>;
struct Compact { std::vector<U> source; std::vector<uint32_t> indices; };
// One grid-local buffer. Input triangles use CCW lattice winding from E05-B;
// reverse to native CCG winding. Preserve original dense sample IDs, no welding.
std::optional<Compact> compact(U grid,int N,const std::vector<Tri>& tris,U byte_limit,U stride) {
  if(N<1||N>4096||!stride)return {};
  U side=U(N)+1,area=side*side;
  if(grid>(std::numeric_limits<U>::max()-(area-1))/area)return {};
  if(tris.size()>UINT32_MAX/3u||tris.size()>byte_limit/12)return {};
  Compact out; std::map<U,uint32_t> remap;
  U left=byte_limit-U(tris.size())*12;
  for(const auto &tri:tris)for(int k:{0,2,1}) {
    auto [x,y]=tri[k];if(x<0||y<0||x>N||y>N)return {};
    U src=grid*area+U(y)*side+U(x);
    auto it=remap.find(src);
    if(it==remap.end()) {
      if(left<stride||out.source.size()>=UINT32_MAX)return {};
      left-=stride;
      auto index=uint32_t(out.source.size());out.source.push_back(src);
      it=remap.emplace(src,index).first;
    }
    out.indices.push_back(it->second);
  }
  return out;
}
} // namespace extreme_ccg
using namespace extreme_ccg;
void check(bool v){if(!v){std::cerr<<"FAIL\n";std::abort();}}
struct Face {int first,count;int start()const{return first;}int size()const{return count;}};
struct Edge {std::vector<std::vector<Coord>> boundary_coords;};
struct Fixture {int grid_size,grids_num;std::vector<Face> faces;std::vector<Edge> adjacent_edges;};
// Build actual CCG-shaped outer rows from polygon face-corner order,
// canonical coarse edge endpoints; mirrors subdiv_ccg.cc's row contract.
Fixture fixture(int N,const std::vector<std::vector<int>>& polygons) {
  Fixture f{N+1,0,{},{}};std::map<std::pair<int,int>,size_t> ids;
  for(auto &p:polygons) {
    int first=f.grids_num,n=int(p.size());f.faces.push_back({first,n});f.grids_num+=n;
    for(int i=0;i<n;i++) {
      int v=p[i],w=p[(i+1)%n],a=first+i,b=first+(i+1)%n;
      auto key=std::minmax(v,w);auto [it,new_edge]=ids.emplace(key,f.adjacent_edges.size());
      if(new_edge)f.adjacent_edges.push_back({});
      std::vector<Coord> row;
      if(v<w){for(int t=N;t>=0;t--)row.push_back({a,N,t});for(int t=0;t<=N;t++)row.push_back({b,t,N});}
      else {for(int t=N;t>=0;t--)row.push_back({b,t,N});for(int t=0;t<=N;t++)row.push_back({a,N,t});}
      f.adjacent_edges[it->second].boundary_coords.push_back(row);
    }
  }return f;
}
int main(){
  int cases=0;
  for(int N:{1,2,4,8,16,32,64})for(int rotate=0;rotate<4;rotate++) {
    std::vector<int> b{1,0,4,5};std::rotate(b.begin(),b.begin()+rotate,b.end());
    auto f=fixture(N,{{0,1,2,3},b});auto g=graph(f);check(bool(g));check(g->links.size()==10);
    // Independently identify expected shared vertex half-edges: both halves
    // must connect different faces, with endpoint coordinates mapping correctly.
    int outer=0;for(auto e:g->links)if(e.a<4&&e.b>=4){outer++;check(e.sa==1||e.sa==2);check(e.sb==1||e.sb==2);
      check(e.a==b[e.b-4]); // first quad uses vertex IDs 0,1,2,3
      auto pa=point(e.a,e.sa,0,N),pb=point(e.b,e.sb,e.reverse?N:0,N);
      auto va=(pa.x==N&&pa.y==N),vb=(pb.x==N&&pb.y==N);check(va==vb);
    }check(outer==2);
    auto bad=f;bad.adjacent_edges[0].boundary_coords[0][0].x=-1;check(!graph(bad));
    bad=f;bad.adjacent_edges[0].boundary_coords.push_back(bad.adjacent_edges[0].boundary_coords[0]);
    check(!graph(bad));++cases;
  }
  auto mixed=fixture(8,{{0,1,2},{1,0,3,4,5}});auto mg=graph(mixed);check(mg&&mg->links.size()==10);
  auto nonmanifold=fixture(4,{{0,1,2},{1,0,3},{0,1,4}});check(!graph(nonmanifold));
  Link e{0,1,1,2,true};auto read=[](Coord p){float t=float(p.grid_index==0?p.y:8-p.x);return std::array<float,3>{t,t*t,t+3};};
  for(int step:{1,2,4,8})check(seam(e,8,step,read));
  check(!seam(e,8,1,[&](Coord p){auto q=read(p);if(p.grid_index==1&&p.x==4)q[0]+=1;return q;}));
  check(!seam(e,8,1,[&](Coord p){auto q=read(p);if(p.grid_index==1)q[2]=std::numeric_limits<float>::quiet_NaN();return q;}));
  for(int N:{1,2,4,8,16,32,64}) {
    std::vector<Tri> t={Tri{P{0,0},P{N,0},P{N,N}},Tri{P{0,0},P{N,N},P{0,N}}};
    U grid=(U{1}<<53)+3,area=U(N+1)*(N+1);if(grid>(UINT64_MAX-area+1)/area)grid=300000000;
    auto c=compact(grid,N,t,72,12);check(c&&c->source.size()==4&&c->indices.size()==6);
    std::array<U,6> expected={0,area-1,U(N),0,U(N)*(N+1),area-1};
    for(int i=0;i<6;i++)check(c->source[c->indices[i]]==grid*area+expected[i]);
    check(!compact(grid,N,t,71,12));check(!compact(UINT64_MAX,N,t,72,12));
  }
  std::cout<<"PASS: "<<cases<<" rotated CCG-shaped fixtures, mixed polygons, seam checks and compact mapping\n";
}
