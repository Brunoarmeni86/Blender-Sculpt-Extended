/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_xperf_normal_hybrid.hh"
#include "BKE_multires_xperf_normal_snapshot.hh"
#include "BKE_multires_xperf_normal_borrowed.hh"
#include <cassert>
#include <iostream>
#include <vector>

using namespace blender::bke::xperf;
using V = std::array<float, 3>;
static V combine(V a, V b, V c, V d)
{
  V v{};
  for (const V &q : {a,b,c,d}) for (int i=0;i<3;++i) v[i] += q[i];
  for (float &f : v) f *= 0.25f;
  return v;
}
static NormalBits bits(V v)
{
  NormalBits b{};
  for (int i=0;i<3;++i) std::memcpy(&b[i], &v[i], sizeof(float));
  return b;
}

int main()
{
  {
    BorrowedNormalHistory<V> history;
    assert(!history.begin(0,10,17));
    assert(history.begin(1,10,17));
    V value{1,2,3};
    bool retried = false;
    HybridReadStats stats;
    auto read = [&](VerifiedBorrowedNormalGrid<V> &candidate) {
      return candidate.read(17,[&](int,int){return value;},
        [&](int,int){return value;},combine,[](int,int,const V &){},stats,retried);
    };
    assert(history.observe(0,read) && stats.misses==1);
    assert(history.observe(1,read) && stats.misses==1);
    assert(history.observe(0,read) && stats.hits==1 && !retried);
    value={4,5,6};
    assert(history.observe(0,read) && retried && stats.misses==1);
    for (int i=2;i<10;++i) assert(history.observe(i,read));
    assert(history.bytes()>0);
    assert(history.begin(2,10,17) && history.bytes()==0 && history.grid_at(0)==-1);
    assert(history.observe(0,read) && stats.misses==1);
    assert(!history.observe(0,[](auto &){return false;}) && history.grid_at(0)==-1);
  }
  constexpr int side = 65, grids = 3;
  const NormalCacheScope scope{1,2,3,4,5};
  /* Immutable procedural quad source, no dense normal dependence. */
  const auto quad = [](uint64_t g, int x, int y) {
    return V{float(g+1), float(x-y)*0.125f, float(x+y)*0.25f};
  };
  const auto expected = [&](uint64_t g, int x, int y) {
    if (x < 2 || y < 2 || x >= side-2 || y >= side-2)
      return NormalBits{0x80000000u, uint32_t(g*side+x), uint32_t(y)};
    return bits(combine(quad(g,x,y),quad(g,x-1,y),quad(g,x-1,y-1),quad(g,x,y-1)));
  };
  const uint64_t dense_bytes = uint64_t(grids)*side*side*sizeof(NormalBits);
  auto dense = std::make_unique<NormalBits[]>(grids*side*side);
  for (int g=0;g<grids;++g) for (int y=0;y<side;++y) for (int x=0;x<side;++x)
    dense[g*side*side+y*side+x]=expected(g,x,y);
  HybridNormalView view;
  const auto read_dense = [&](uint64_t g,int x,int y) { return dense[g*side*side+y*side+x]; };
  assert(!view.bind(scope,grids,side,5,1,read_dense));
  assert(view.bind(scope,grids,side,5,dense_bytes-1,read_dense));
  assert(view.bytes() < dense_bytes);
  HybridReadStats first;
  for (int g=0;g<grids;++g) {
    std::vector<uint8_t> seen(side*side);
    assert(view.read_grid<V>(scope,g,quad,combine,[&](int x,int y,const NormalBits &b) {
      assert(!seen[y*side+x]++ && b==read_dense(g,x,y));
    },first));
    for (auto v:seen) assert(v==1);
  }
  assert(first.band+first.interior==grids*side*side);
  dense.reset(); /* Actual dense reference allocation destroyed. */
  HybridReadStats repeat;
  for (int round=0;round<3;++round) for (int g=0;g<grids;++g)
    assert(view.read_grid<V>(scope,g,quad,combine,[&](int x,int y,const NormalBits &b) {
      assert(b==expected(g,x,y));
    },repeat));
  assert(repeat.band+repeat.interior==3*grids*side*side);
  assert(!view.read_grid<V>({1,2,3,4,6},0,quad,combine,[](int,int,const NormalBits &){},repeat));
  view.retire();
  assert(view.bytes()==0);
  assert(!view.read_grid<V>(scope,0,quad,combine,[](int,int,const NormalBits &){},repeat));
  /* Single-tile case guarantees a true hit, independently of collisions. */
  HybridNormalView one;
  assert(one.bind(scope,1,17,1,100000,[](uint64_t,int,int){return NormalBits{};}));
  HybridReadStats reuse;
  auto emit=[](int,int,const NormalBits &){};
  assert(one.read_grid<V>(scope,0,quad,combine,emit,reuse));
  assert(one.read_grid<V>(scope,0,quad,combine,emit,reuse));
  assert(reuse.hits==1 && reuse.misses==1);
  /* A streaming scan must not evict a resident hot tile. With one slot,
   * a normal cached read of grid 1 would otherwise evict grid 0. */
  {
    HybridNormalView streaming;
    assert(streaming.bind(scope,2,17,1,100000,[](uint64_t,int,int){return NormalBits{};}));
    HybridReadStats first, scan, repeat;
    assert(streaming.read_grid<V>(scope,0,quad,combine,emit,first));
    assert(streaming.read_grid<V>(scope,1,quad,combine,emit,scan,false));
    assert(scan.streamed_tiles==1 && scan.hits==0 && scan.misses==0);
    assert(streaming.read_grid<V>(scope,0,quad,combine,emit,repeat));
    assert(first.misses==1 && repeat.hits==1 && repeat.misses==0);
  }
  {
    constexpr int s = 17;
    std::vector<V> positions(s*s,V{1,2,3}), current(s*s,V{1,2,3}), out(s*s);
    VerifiedHybridSnapshot<V> snapshot;
    HybridReadStats stats;
    bool reused = false;
    const auto read = [&]() {
      return snapshot.read(s,[&](int i){return positions[i];},
        [&](int i){return current[i];},
        [](const V *p,int n,int x,int y){return p[y*n+x];},
        combine,[&](int i,const V &v){out[i]=v;},stats,reused);
    };
    assert(read() && !reused && stats.misses==1);
    assert(read() && reused && stats.hits==1 && out==current);
    positions[0][0]=2;
    assert(read() && !reused && stats.misses==1);
    current[0][0]=-0.0f;
    assert(!read() && reused && snapshot.bytes()==0);
    assert(read() && !reused && out==current);
    current[2*s+2][0]=9;
    assert(!read() && snapshot.bytes()==0);
    current[2*s+2][0]=1;
    positions[0][0]=std::numeric_limits<float>::quiet_NaN();
    assert(!read() && snapshot.bytes()==0);
  }
  {
    constexpr int s=17;
    V qvalue{1,2,3};
    std::vector<V> dense(s*s,qvalue), out(s*s);
    VerifiedBorrowedNormalGrid<V> a,b;
    HybridReadStats stats;
    bool retried=false;
    const auto read=[&](VerifiedBorrowedNormalGrid<V> &c) {
      return c.read(s,[&](int x,int y){return dense[y*s+x];},
        [&](int,int){return qvalue;},combine,
        [&](int x,int y,const V &v){out[y*s+x]=v;},stats,retried);
    };
    assert(read(a) && stats.misses==1 && !retried && out==dense);
    assert(read(b) && stats.misses==1);
    assert(read(a) && stats.hits==1 && !retried && out==dense);
    /* Band history can change without invalidating the interior cache. */
    dense[0][0]=-0.0f;
    assert(read(a) && stats.hits==1 && !retried && bits(out[0])==bits(dense[0]));
    /* Geometry producer change invalidates only this candidate on demand. */
    qvalue={4,5,6};
    for (int y=2;y<s-2;++y) for (int x=2;x<s-2;++x) dense[y*s+x]=qvalue;
    assert(read(a) && retried && stats.misses==1 && out==dense);
    qvalue={1,2,3};
    for (int y=2;y<s-2;++y) for (int x=2;x<s-2;++x) dense[y*s+x]=qvalue;
    assert(read(b) && stats.hits==1 && !retried && out==dense);
    dense[2*s+2][0]=42;
    assert(!read(b) && retried && b.bytes()==0);
    dense[0][0]=std::numeric_limits<float>::quiet_NaN();
    assert(!read(a) && a.bytes()==0);
  }
  {
    constexpr int s=257;
    static_assert(borrowed_normal_sample_limit==66049);
    VerifiedBorrowedNormalGrid<V> candidate;
    HybridReadStats stats;
    bool retried=false;
    const V v{1,2,3};
    std::vector<uint8_t> seen(s*s,0);
    assert(candidate.read(s,[&](int,int){return v;},
        [&](int,int){return v;},combine,
        [&](int x,int y,const V &n){assert(n==v && !seen[y*s+x]++);},
        stats,retried));
    assert(stats.band==2040 && stats.interior==64009 && !retried);
    for (uint8_t n:seen) assert(n==1);
    assert(!candidate.read(258,[&](int,int){return v;},
        [&](int,int){return v;},combine,[](int,int,const V &){assert(false);},
        stats,retried));
    assert(candidate.bytes()==0);
  }
  {
    constexpr int s=65, n=3;
    auto reference=std::make_unique<NormalBits[]>(n*s*s);
    const auto source=[&](uint64_t g,int x,int y) {
      NormalBits b=expected(g,x,y);
      if (g==1 && x==3 && y==3) b[0]^=1;
      if (g==2 && x>=50 && y>=50 && x<s-2 && y<s-2) b[1]^=1;
      return b;
    };
    for (int g=0;g<n;++g) for (int y=0;y<s;++y) for (int x=0;x<s;++x)
      reference[g*s*s+y*s+x]=source(g,x,y);
    const auto dense_read=[&](uint64_t g,int x,int y) { return reference[g*s*s+y*s+x]; };
    HybridNormalView adaptive;
    assert(!adaptive.bind_adaptive<V>(scope,n,s,5,1,dense_read,quad,combine));
    assert(adaptive.bind_adaptive<V>(scope,n,s,5,dense_bytes-1,dense_read,quad,combine));
    /* One full tile and one 13x13 clipped tile, not individual samples. */
    assert(adaptive.explicit_samples()==256+169 && adaptive.bytes()<dense_bytes);
    reference.reset();
    HybridReadStats stats;
    for (int pass=0;pass<2;++pass) for (int g=0;g<n;++g) {
      std::vector<uint8_t> seen(s*s);
      assert(adaptive.read_grid<V>(scope,g,quad,combine,[&](int x,int y,const NormalBits &b) {
        assert(!seen[y*s+x]++ && b==source(g,x,y));
      },stats));
      for (auto v:seen) assert(v==1);
    }
    assert(stats.explicit_tiles==4 && stats.explicit_samples==2*(256+169));
    adaptive.retire();
    assert(adaptive.bytes()==0);
    HybridNormalView all_explicit;
    assert(!all_explicit.bind_adaptive<V>(scope,n,s,5,dense_bytes-1,
      [](uint64_t,int,int){return NormalBits{0x3f800000u,0x3f800000u,0x3f800000u};},
      [](uint64_t,int,int){return V{4,5,6};},combine));
    assert(all_explicit.bytes()==0);
  }
  std::cout << "PASS detached dense release, independent exact replay, cache hit, scope, budget, retirement\n";
}
