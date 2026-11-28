#include <thread>
#include <atomic>
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_local_v04.hh"
#include "pp06_pre_r6_frozen.hh"
#include <iostream>
namespace pre_r6=blender::ed::sculpt_paint::color::color_local_pre_r6;
using namespace blender::ed::sculpt_paint::color::color_local_v04;
static void flag(const char *name,bool on){
#ifdef _WIN32
  _putenv_s(name,on?"1":"0");
#else
  setenv(name,on?"1":"0",1);
#endif
}
int main(){
  const char *flags[]={"BLENDER_PP_DENSE_GRAPH_V01","BLENDER_PP_PAGED_OWNER_V01","BLENDER_PP_CONTIGUOUS_SOURCE_V01","BLENDER_PP_REUSE_ADJACENCY_V01","BLENDER_PP_GRAPH_SCRATCH_V01"};
  for(int mode=0;mode<8;++mode){
    std::unordered_map<int,float> influence;
    for(int i=0;i<4096;++i)if(i%7!=0)influence.emplace(i,float(i%13+1)/14);
    auto sample=[](int i,RGBA &c){if(i<0||i>=4096)return false;c={float(i%17)/17,float(i%31)/31,.4f,float(i%9)/9};return true;};
    auto copies=[&](int i){std::vector<int> v;if(mode&1){if(i%64==0)v.push_back(i+1);if(i%64==1)v.push_back(i-1);}return v;};
    auto neighbors=[](int i){std::vector<int> v;for(int d:{-64,-1,1,64})if(i+d>=0&&i+d<4096)v.push_back(i+d);return v;};
    auto hidden=[&](int i){return (mode&2)&&i%19==0;};
    auto weight=[](int a,int b){return 1.0/(1+std::abs(a-b));};
    auto run=[&](Result &r){return calculate(influence,sample,copies,neighbors,hidden,r,weight,bool(mode&4),8192);};
    for(auto f:flags)flag(f,false);
    Result ref;if(!run(ref))return 1;
    if(ref.writes.empty())return 2;
    pre_r6::Result historical;
    if(!pre_r6::calculate(influence,sample,copies,neighbors,hidden,historical,weight,bool(mode&4),8192))return 31;
    if(historical.source!=ref.source||historical.writes!=ref.writes||
       historical.groups!=ref.groups||historical.sampled_count!=ref.sampled_count)return 32;
    for(int mask=1;mask<32;++mask){
      for(int j=0;j<5;++j)flag(flags[j],mask&(1<<j));
      Result got;if(!run(got))return 3;
      if(ref.sampled_count!=got.sampled_count)return 5;
      Result compact;
      if(!calculate(influence,sample,copies,neighbors,hidden,compact,weight,bool(mode&4),8192,{},true))return 6;
      if(compact.writes!=ref.writes||compact.sampled_count!=ref.source.size()||compact.groups!=ref.groups)return 7;
      for(const auto &w:ref.writes){const auto f=compact.source.find(w.first);if(f==compact.source.end()||f->second!=ref.source.at(w.first))return 8;}
      if((mask&4)&&compact.source.size()!=ref.writes.size())return 9;
      if(mask&4){
        Result stream;
        if(!calculate(influence,sample,copies,neighbors,hidden,stream,weight,bool(mode&4),8192,{},true,true))return 24;
        if(!stream.source.empty()||!stream.writes.empty()||stream.delta_stream.size()!=ref.writes.size()||
           stream.sampled_count!=ref.sampled_count||stream.groups!=ref.groups)return 25;
        std::unordered_set<int> seen;
        for(const auto &entry:stream.delta_stream){
          if(!seen.insert(entry.first).second)return 26;
          const auto w=ref.writes.find(entry.first);
          if(w==ref.writes.end()||w->second!=entry.second.after||ref.source.at(entry.first)!=entry.second.before)return 27;
        }
      }
      if(ref.source!=got.source||ref.writes!=got.writes||ref.groups!=got.groups){std::cerr<<"Mismatch "<<mode<<" "<<mask<<"\n";return 4;}
    }
  }
  for(int mask=0;mask<32;++mask){
    for(int j=0;j<5;++j)flag(flags[j],mask&(1<<j));
    std::unordered_map<int,float> factors{{0,1.f},{1,1.f}};
    auto sample=[](int,RGBA &c){c={.2f,.3f,.4f,1.f};return true;};
    auto copies=[](int i){return std::vector<int>{1-i};};
    auto neighbors=[](int){return std::vector<int>{};};
    auto hidden=[](int){return false;};
    auto transform=[](int,const RGBA &before,float,RGBA &after){after=before;return true;};
    Result result;
    PaintResult paint;
    for(float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}){
      factors[1]=invalid;
      if(calculate(factors,sample,copies,neighbors,hidden,result))return 10;
      if(calculate_paint(factors,sample,copies,hidden,paint,2,transform))return 11;
    }
    factors[1]=1.f;
    auto overflow=[](int,RGBA &c){c.fill(std::numeric_limits<float>::max());return true;};
    if(calculate(factors,overflow,copies,neighbors,hidden,result))return 12;
    if(calculate_paint(factors,overflow,copies,hidden,paint,2,transform))return 13;
    if(calculate(factors,sample,copies,neighbors,hidden,result,UnitWeight{},false,1))return 14;
    if(!calculate(factors,sample,copies,neighbors,hidden,result,UnitWeight{},false,2))return 15;
  }
  /* Independent expected values: transitive seam 0--1--2, neighbor 3. */
  for(int mask=0;mask<32;++mask){
    for(int j=0;j<5;++j)flag(flags[j],mask&(1<<j));
    std::unordered_map<int,float> factors{{0,1.f},{1,1.f},{2,1.f}};
    auto sample=[](int i,RGBA &c){c={i==3?1.f:0.f,0.f,0.f,float(i)/4};return true;};
    auto copies=[](int i){if(i==0)return std::vector<int>{1};if(i==1)return std::vector<int>{0,2};if(i==2)return std::vector<int>{1};return std::vector<int>{};};
    auto neighbors=[](int i){return i==0?std::vector<int>{3}:std::vector<int>{};};
    Result r;
    for(bool protect:{false,true}){
      auto hidden=[&](int i){return protect&&i==2;};
      if(!calculate(factors,sample,copies,neighbors,hidden,r,UnitWeight{},false,4,{},true))return 16;
      if(protect){if(!r.writes.empty()||r.sampled_count!=3)return 17;}
      else{
        if(r.writes.size()!=3||r.sampled_count!=4||r.groups!=2)return 18;
        for(int i=0;i<3;++i){
          const RGBA expected{1.f,0.f,0.f,float(i)/4};
          if(r.writes.at(i)!=expected)return 19;
        }
      }
    }
    factors.erase(2);
    auto visible=[](int){return false;};
    if(calculate(factors,sample,copies,neighbors,visible,r,UnitWeight{},false,2))return 20;
    if(!calculate(factors,sample,copies,neighbors,visible,r,UnitWeight{},false,3)||!r.writes.empty())return 21;
  }
  /* Environment is fixed before launching threads. */
  for(int j=0;j<5;++j)flag(flags[j],true);
  std::unordered_map<int,float> concurrent_factors;
  for(int i=0;i<4096;++i)concurrent_factors.emplace(i,1.f);
  auto cs=[](int i,RGBA &c){c={float(i%17)/17.f,0.f,0.f,1.f};return true;};
  auto cd=[](int){return std::vector<int>{};};
  auto cn=[](int i){return std::vector<int>{i-1,i+1};};
  auto ch=[](int){return false;};
  Result expected;
  if(!calculate(concurrent_factors,cs,cd,cn,ch,expected,UnitWeight{},false,8192,{},true))return 22;
  std::atomic<bool> ok{true};
  std::vector<std::thread> workers;
  for(int t=0;t<4;++t)workers.emplace_back([&]{
    for(int repeat=0;repeat<8;++repeat){
      Result actual;
      if(!calculate(concurrent_factors,cs,cd,cn,ch,actual,UnitWeight{},false,8192,{},true)||
         actual.writes!=expected.writes||actual.source!=expected.source||
         actual.sampled_count!=expected.sampled_count||actual.groups!=expected.groups)ok.store(false);
    }
  });
  for(auto &worker:workers)worker.join();
  if(!ok.load())return 23;
  /* Sparse page saturation, dense promotion, negative and INT_MAX indices. */
  for(int mode=0;mode<3;++mode){
    std::unordered_map<int,float> factors;
    if(mode!=1){
      for(int i=0;i<128;++i){
        factors.emplace(i,1.f);
        factors.emplace(std::numeric_limits<int>::max()-i,1.f);
      }
    }
    if(mode!=0)for(int i=0;i<8300;++i)factors.emplace((1000+i)*256,1.f);
    factors.emplace(-1,1.f);factors.emplace(-256,1.f);
    auto sample=[](int i,RGBA &c){c={float(i%17+17)/34.f,0.f,0.f,1.f};return true;};
    auto copies=[](int){return std::vector<int>{};};
    auto neighbors=[](int i){return std::vector<int>{i==0?1:0};};
    auto hidden=[](int){return false;};
    for(auto f:flags)flag(f,false);
    flag("BLENDER_PP_ADAPTIVE_OWNER_V01",false);
    Result ref;
    if(!calculate(factors,sample,copies,neighbors,hidden,ref,UnitWeight{},true,20000))return 28;
    for(int variant=0;variant<2;++variant){
      for(auto f:flags)flag(f,true);
      flag("BLENDER_PP_ADAPTIVE_OWNER_V01",variant!=0);
      Result got;
      if(!calculate(factors,sample,copies,neighbors,hidden,got,UnitWeight{},true,20000))return 29;
      if(got.source!=ref.source||got.writes!=ref.writes||
         got.groups!=ref.groups||got.sampled_count!=ref.sampled_count)return 30;
    }
  }
  flag("BLENDER_PP_ADAPTIVE_OWNER_V01",false);
  std::cout<<"PP06_REFERENCE_PASS\n";
}
