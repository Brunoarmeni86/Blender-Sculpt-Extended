/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP01-B3/B4: standalone synthetic model; serialized publication only. */
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <unordered_map>
#include <vector>
using U = uint64_t;
constexpr U N = 300000000, P = 4096, W = P/64;
using Page = std::array<U,W>;
struct Range { U a,b; };
static void check(bool b) { if (!b) std::abort(); }
static U low(U n) { return n==64 ? ~U(0) : (U(1)<<n)-1; }
struct Sparse {
  std::unordered_map<U,Page> pages;
  U epoch=0;
  bool valid=true;
  void clear(U e) { pages.clear(); epoch=e; valid=true; }
  void mark(Range r) {
    if (!valid || r.a>r.b || r.b>N) { valid=false; return; }
    while(r.a<r.b) {
      auto &p=pages.try_emplace(r.a/P,Page{}).first->second;
      U end=std::min(r.b,(r.a/P+1)*P);
      while(r.a<end) {
        U o=r.a%64,n=std::min(end-r.a,64-o);
        p[(r.a%P)/64]|=low(n)<<o; r.a+=n;
      }
    }
  }
  // Preflight epoch/validity; allocation failure is not modeled here.
  bool merge(const Sparse &s) {
    if (!valid || !s.valid || s.epoch!=epoch) return false;
    for (const auto &kv:s.pages) {
      auto &p=pages.try_emplace(kv.first,Page{}).first->second;
      for(U i=0;i<W;++i) p[i]|=kv.second[i];
    }
    return true;
  }
};
struct Dense {
  std::vector<U> words=std::vector<U>((N+63)/64);
  std::vector<U> dirty;
  void clear() { for(U i:dirty) words[i]=0; dirty.clear(); }
  void add(U i,U mask) { if(mask) { if(!words[i]) dirty.push_back(i); words[i]|=mask; } }
  void mark(Range r) {
    check(r.a<=r.b && r.b<=N);
    while(r.a<r.b) {
      U o=r.a%64,n=std::min(r.b-r.a,64-o);
      add(r.a/64,low(n)<<o); r.a+=n;
    }
  }
  void import(const Sparse &s) {
    check(s.valid);
    for(const auto &kv:s.pages) for(U i=0;i<W;++i) {
      U k=kv.first*W+i; if(k<words.size()) add(k,kv.second[i]);
    }
  }
};
static void parity(const Sparse &s,const Dense &d) {
  check(s.valid);
  for(U i=0;i<d.words.size();++i) {
    auto p=s.pages.find(i/W);
    check(d.words[i]==(p==s.pages.end()?0:p->second[i%W]));
  }
}
static bool convert(const Sparse &s, Dense &out, U budget_words) {
  // Prototype admission: conservative dirty-index count, excludes allocator overhead.
  if(!s.valid || budget_words<out.words.size() || !out.dirty.empty() ||
     s.pages.size()*W>budget_words-out.words.size()) return false;
  out.import(s); return true;
}
static void parallel_mark(const std::vector<Range>&r,Sparse &out,std::array<Sparse,4>&local,U epoch) {
  out.clear(epoch);
  std::array<std::thread,4> ts;
  for(U t=0;t<4;++t) {
    local[t].clear(epoch);
    ts[t]=std::thread([&,t]{for(U i=t;i<r.size();i+=4) local[t].mark(r[i]);});
  }
  for(auto &t:ts) t.join();
  for(const auto &j:local) check(out.merge(j));
}
using Clock=std::chrono::steady_clock;
template<class F> static double bench(F f) {
  std::vector<double> times;
  for(int i=0;i<13;++i) { auto a=Clock::now(); f(U(i)); auto b=Clock::now();
    if(i>1) times.push_back(std::chrono::duration<double,std::micro>(b-a).count()); }
  std::sort(times.begin(),times.end()); return times[5];
}
int main() {
  Sparse s,out; Dense d,converted; std::array<Sparse,4> local;
  std::vector<Range> boundary{{0,1},{63,65},{4095,4097},{N-1,N},{8000,16000},{8001,9000}};
  for(auto r:boundary) {s.mark(r);d.mark(r);} parity(s,d);
  parallel_mark(boundary,out,local,1); parity(out,d);
  check(!out.merge(s)); parity(out,d); // stale epoch
  check(!convert(out,converted,1) && converted.dirty.empty());
  check(convert(out,converted,converted.words.size()+out.pages.size()*W)); parity(out,converted);
  check(!convert(out,converted,~U(0))); // nonempty destination
  s.mark({N,N+1}); check(!out.merge(s)); parity(out,d);
  d.clear(); converted.clear(); out.clear(2); parity(out,d); parity(out,converted);
  std::cout<<"correctness: PASS (word parity, stale/invalid merge, conversion refusal, reset)\n";
  std::vector<Range> clustered, scattered, broad;
  U seed=42;
  for(U i=0;i<256;++i) clustered.push_back({8192+i*32,8192+i*32+512});
  for(U i=0;i<8192;++i) {seed=seed*6364136223846793005ULL+1; U a=(seed>>16)%N; scattered.push_back({a,a+1});}
  for(U i=0;i<256;++i) broad.push_back({i*12000,(i+1)*12000});
  std::cout<<"workload,dense_reuse_us,sparse_reuse_us,parallel_4_spawn_merge_us,pages,dirty_words\n";
  for(auto item:{std::pair{"clustered",&clustered},{"scattered",&scattered},{"broad_3M",&broad}}) {
    auto &r=*item.second;
    double a=bench([&](U){d.clear();for(auto x:r)d.mark(x);});
    double b=bench([&](U e){s.clear(e);for(auto x:r)s.mark(x);});
    double c=bench([&](U e){parallel_mark(r,out,local,e);});
    parity(s,d); parity(out,d);
    std::cout<<item.first<<','<<a<<','<<b<<','<<c<<','<<s.pages.size()<<','<<d.dirty.size()<<'\n';
  }
}
