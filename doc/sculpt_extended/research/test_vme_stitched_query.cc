// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_stitched_query.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
using namespace vme;

static Vec3 quad_normal(const Vec3 &a,const Vec3 &b,const Vec3 &c,const Vec3 &d) {
  Vec3 u{},v{};
  for(int k=0;k<3;++k){u[k]=a[k]-c[k];v[k]=b[k]-d[k];}
  Vec3 n{u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]};
  float len=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
  if(len>0){float inv=1.f/len;for(auto &x:n)x*=inv;}
  return n;
}
struct Fixture {
  std::vector<std::vector<Corner>> faces;
  std::unordered_map<U64,std::array<U64,2>> edges;
  std::vector<unsigned> counts;
  U64 grids=0;
  explicit Fixture(const std::vector<std::vector<U64>> &verts) {
    std::map<std::pair<U64,U64>,U64> keys;
    for(auto &face:verts){
      std::vector<Corner> row;
      for(std::size_t i=0;i<face.size();++i){
        U64 a=face[i],b=face[(i+1)%face.size()];
        auto key=std::make_pair(std::min(a,b),std::max(a,b));
        auto it=keys.find(key);
        if(it==keys.end()){
          U64 id=keys.size();
          it=keys.emplace(key,id).first;
          edges.emplace(id,std::array<U64,2>{b,a}); // deliberately reversed
        }
        row.push_back({a,it->second});
      }
      faces.push_back(row);counts.push_back(unsigned(row.size()));grids+=row.size();
    }
  }
};
static Raw value(Sample s) {
  return {{float(s.x)*.125f+float(s.grid)*.001f,
           float(s.y)*.125f-float(s.grid)*.002f,
           float((s.x*7+s.y*3+s.grid*5)%17)*.003f},
          float((s.x+s.y+s.grid)%9)*.125f};
}
struct Source {
  Binding id{1,2,3,4,5,6,7,4};
  U64 calls=0,stale=0,fail=0;
  Binding binding()const{return id;}
  bool evaluate(Sample s,Ptex,Raw &r){
    ++calls;r=value(s);if(calls==stale)++id.payload;return calls!=fail;
  }
};
static std::array<float,7> pack(const Surface &s) {
  return {s.position[0],s.position[1],s.position[2],s.normal[0],s.normal[1],s.normal[2],s.mask};
}
/* Independent literal dense staging. Full face normal arrays, edge rows
 * and ordered face/vertex loops. No regional topology/query methods. */
static std::vector<std::array<float,7>> dense(const Fixture &f,const Layout &l) {
  const unsigned N=l.cells(),side=l.side();
  std::vector<std::array<float,7>> d(std::size_t(l.count()));
  auto idx=[&](U64 g,unsigned x,unsigned y){return std::size_t((g*side+y)*side+x);};
  for(U64 g=0;g<l.grids();++g){
    std::vector<Vec3> p(side*side),fn(N*N);
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
      Raw r=value({g,x,y});p[y*side+x]=r.position;
      d[idx(g,x,y)]={r.position[0],r.position[1],r.position[2],0,0,0,r.mask};
    }
    for(unsigned y=0;y<N;++y)for(unsigned x=0;x<N;++x)
      fn[y*N+x]=quad_normal(p[(y+1)*side+x],p[(y+1)*side+x+1],p[y*side+x+1],p[y*side+x]);
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
      Vec3 a{};unsigned count=0;
      const int dx[]={0,-1,-1,0},dy[]={0,0,-1,-1};
      for(int k=0;k<4;++k){
        int cx=int(x)+dx[k],cy=int(y)+dy[k];
        if(cx<0||cy<0||cx>=int(N)||cy>=int(N))continue;
        for(int c=0;c<3;++c)a[c]+=fn[unsigned(cy)*N+unsigned(cx)][c];
        ++count;
      }
      for(int c=0;c<3;++c)d[idx(g,x,y)][3+c]=a[c]*(1.f/float(count));
    }
  }
  auto mean=[&](const std::vector<std::size_t> &group){
    if(group.size()<2)return;
    std::array<float,7> a{};
    for(auto i:group)for(int c=0;c<7;++c)a[c]+=d[i][c];
    for(auto &x:a)x*=1.f/float(group.size());
    for(auto i:group)d[i]=a;
  };
  std::map<U64,std::vector<std::vector<std::size_t>>> edges;
  std::map<U64,std::vector<std::size_t>> verts;
  U64 start=0;
  for(auto &face:f.faces){
    for(U64 i=0;i<face.size();++i){
      U64 g=start+i,next=start+(i+1)%face.size();
      auto c=face[i];
      verts[c.vertex].push_back(idx(g,N,N));
      std::vector<std::size_t> row;
      for(unsigned k=0;k<=N;++k)row.push_back(idx(g,N,N-k));
      for(unsigned k=0;k<=N;++k)row.push_back(idx(next,k,N));
      if(f.edges.at(c.edge)[0]!=c.vertex)std::reverse(row.begin(),row.end());
      edges[c.edge].push_back(std::move(row));
    }
    start+=face.size();
  }
  for(int pass=0;pass<2;++pass){
    start=0;
    for(auto &face:f.faces){
      std::vector<std::size_t> center;
      for(U64 i=0;i<face.size();++i){
        U64 g=start+i,next=start+(i+1)%face.size();
        center.push_back(idx(g,0,0));
        for(unsigned k=1;k<=N;++k){
          auto a=idx(g,k,0),b=idx(next,0,k);
          for(int c=0;c<7;++c)d[a][c]=d[b][c]=(d[a][c]+d[b][c])*.5f;
        }
      }
      mean(center);start+=face.size();
    }
  }
  for(int pass=0;pass<2;++pass){
    for(auto &e:edges)for(unsigned k=1;k<2*side-1;++k){
      std::vector<std::size_t> group;
      for(auto &r:e.second)group.push_back(r[k]);
      mean(group);
    }
    for(auto &v:verts)mean(v.second);
  }
  return d;
}
int main(){
  auto never=[](){return false;};
  for(const auto &faces:std::vector<std::vector<std::vector<U64>>>{
       {{0,1,2,3}},{{0,1,2,3},{1,0,4,5}},{{0,1,2},{1,0,3,4,5},{0,1,6}},
       {{0,1,2},{0,2,3},{0,3,4},{0,4,5},{0,5,1}}}){
    Fixture f(faces);
    auto t=*StitchTopology::make(f.faces,f.edges);
    auto m=*FaceMap::make(f.counts);
    for(unsigned level:{1u,3u,4u}){
      auto l=*Layout::make(f.grids,level,3);
      auto ref=dense(f,l);
      Source s;s.id.level=level;
      for(U64 g=0;g<l.grids();++g)for(unsigned y=0;y<l.axis();++y)for(unsigned x=0;x<l.axis();++x){
        Tile tile{g,x,y};
        auto r=query_stitched_tile(l,m,t,tile,s.id,{10000,30000,10000},s,quad_normal,never);
        assert(r.status==Status::ok);
        auto rect=*l.rect(tile);std::size_t i=0;
        for(unsigned sy=rect.y0;sy<=rect.y1;++sy)for(unsigned sx=rect.x0;sx<=rect.x1;++sx){
          auto a=pack(r.values[i++]);auto b=ref[*l.index({g,sx,sy})];
          assert(std::memcmp(a.data(),b.data(),sizeof(a))==0);
        }
        assert(i==r.values.size());
      }
    }
  }
  std::vector<std::vector<U64>> faces;
  for(U64 i=0;i<1536;++i)faces.push_back({4*i,4*i+1,4*i+2,4*i+3});
  Fixture f(faces);auto t=*StitchTopology::make(f.faces,f.edges);
  auto m=*FaceMap::make(f.counts);auto l=*Layout::make(f.grids,9,32);
  Source s;s.id.level=9;Tile tile{1000,3,4};
  auto r=query_stitched_tile(l,m,t,tile,s.id,{2000,5000,1089*28},s,quad_normal,never);
  assert(r.status==Status::ok && r.values.size()==1089 && r.raw_calls==1225);
  assert(r.cache_entries<=5000 && l.count()==405805056);
  assert(r.scratch_peak_bytes>0 && r.scratch_peak_bytes<=8*1024*1024);
  auto exact=query_stitched_tile(l,m,t,tile,s.id,{2000,5000,1089*28,r.scratch_peak_bytes},s,quad_normal,never);
  assert(exact.status==Status::ok && exact.scratch_peak_bytes==r.scratch_peak_bytes);
  for(std::size_t i=0;i<r.values.size();++i){auto a=pack(r.values[i]),b=pack(exact.values[i]);assert(std::memcmp(a.data(),b.data(),sizeof(a))==0);}
  auto limited=query_stitched_tile(l,m,t,tile,s.id,{2000,5000,1089*28,r.scratch_peak_bytes-1},s,quad_normal,never);
  assert(limited.status==Status::budget && limited.values.empty() && limited.scratch_peak_bytes<r.scratch_peak_bytes);
  ScratchResource resource(256);
  {std::pmr::vector<unsigned char> data(&resource);data.resize(128);assert(resource.live()>=128 && resource.peak()<=256);}
  assert(resource.live()==0);
  bool refused=false;try{(void)resource.allocate(257);}catch(const ScratchLimit &){refused=true;}
  assert(refused && resource.live()==0);
  std::cout<<"VME_STITCH_L9_LOGICAL output="<<r.values.size()<<" raw="<<r.raw_calls
           <<" cache_entries="<<r.cache_entries<<" bytes="<<r.values.size()*sizeof(Surface)
           <<" scratch_peak="<<r.scratch_peak_bytes<<" native=0\n";
  auto b=query_stitched_tile(l,m,t,tile,s.id,{10,5000,1089*28},s,quad_normal,never);
  assert(b.status==Status::budget && b.values.empty() && b.raw_calls==10);
  b=query_stitched_tile(l,m,t,tile,s.id,{2000,10,1089*28},s,quad_normal,never);
  assert(b.status==Status::budget && b.values.empty() && b.cache_entries<=10);
  Source fault;fault.id.level=9;fault.stale=3;
  b=query_stitched_tile(l,m,t,tile,fault.id,{2000,5000,1089*28},fault,quad_normal,never);
  assert(b.status==Status::stale && b.values.empty());
  Source cancel;cancel.id.level=9;
  b=query_stitched_tile(l,m,t,tile,cancel.id,{2000,5000,1089*28},cancel,quad_normal,[&](){return cancel.calls>=12;});
  assert(b.status==Status::cancelled && b.values.empty());
  Source failed;failed.id.level=9;failed.fail=3;
  b=query_stitched_tile(l,m,t,tile,failed.id,{2000,5000,1089*28},failed,quad_normal,never);
  assert(b.status==Status::evaluator_refused && b.values.empty());
  assert(!StitchTopology::make({{{0,0},{0,1},{2,2}}},f.edges));
  std::cout<<"VME_STITCH_QUERY_PASS\n";
}
