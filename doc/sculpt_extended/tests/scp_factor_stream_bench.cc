// Standalone C++17 benchmark; not wired into Blender.
// cl /O2 /EHsc /std:c++17 scp_factor_stream_bench.cc
// g++ -O3 -std=c++17 scp_factor_stream_bench.cc -o scp_bench
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>
using Entry=std::pair<int,float>;
using Stream=std::vector<Entry>;
using Clock=std::chrono::steady_clock;
static Stream reference(const Stream& in, bool sorted=true) {
  std::unordered_map<int,float> m;
  m.max_load_factor(.7f);
  m.reserve(std::min<size_t>(4096,in.size()));
  for(auto e:in) if(std::isfinite(e.second)&&e.second>0) m.emplace(e);
  Stream out(m.begin(),m.end());
  if(sorted) std::sort(out.begin(),out.end(),[](auto a,auto b){return a.first<b.first;});
  return out;
}
static Stream candidate(const Stream& in) {
  Stream out;
  out.reserve(std::min<size_t>(4096,in.size()));
  for(auto e:in) if(std::isfinite(e.second)&&e.second>0) out.push_back(e);
  // Stable order is necessary to preserve first insertion on duplicates.
  auto less=[](auto a,auto b){return a.first<b.first;};
  if(!std::is_sorted(out.begin(),out.end(),less))
    std::stable_sort(out.begin(),out.end(),less);
  out.erase(std::unique(out.begin(),out.end(),[](auto a,auto b){return a.first==b.first;}),out.end());
  return out;
}
template<class F> static double measure(F f,const Stream& in,const Stream& expected) {
  std::vector<double> times;
  for(int i=0;i<13;++i) {
    auto t=Clock::now(); auto result=f(in);
    auto end=Clock::now();
    std::sort(result.begin(),result.end(),[](auto a,auto b){return a.first<b.first;});
    if(result!=expected) {std::cerr<<"MISMATCH\n";std::exit(1);}
    if(i>=2) times.push_back(std::chrono::duration<double,std::milli>(end-t).count());
  }
  std::sort(times.begin(),times.end());return times[times.size()/2];
}
int main() {
  std::mt19937 rng(42);
  for(int n:{4096,65536,1048576}) for(int density:{1,10,100}) for(bool shuffled:{false,true}) {
    Stream in;in.reserve(n+n/64);
    for(int i=0;i<n;++i) {
      float f=(rng()%100)<unsigned(density)?float(1+rng()%1000)/1000:0;
      in.emplace_back(i,f);
      if(i%64==0)in.emplace_back(i,.5f);
    }
    if(shuffled)std::shuffle(in.begin(),in.end(),rng);
    auto expected=reference(in);
    auto a=measure([](const Stream& s){return reference(s,false);},in,expected),b=measure(candidate,in,expected);
    std::cout<<n<<" density="<<density<<" shuffled="<<shuffled<<" active="<<expected.size()
             <<" reference_ms="<<a<<" candidate_ms="<<b<<" ratio="<<a/b<<"\n";
  }
  std::cout<<"SCP_FACTOR_STREAM_PASS\n";
}
// Reference iteration is unsorted; validation sorting is outside timing.
// Both paths materialize a vector for comparison; native hash consumers may not.
// Seam order and native consumers must be audited before integration.
