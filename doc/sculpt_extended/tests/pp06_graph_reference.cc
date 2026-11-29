#include <thread>
#include <atomic>
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_local_v04.hh"
#include "pp06_pre_r6_frozen.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_pp07_topology.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_v04_project.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_factor_stream_v01.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_pp08_stencil.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_smear_v03_math.hh"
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
  /* PP07: compare compact Paint deltas with the original before/after route.
   * Include seams, missing influence, hidden members, and high sample counts. */
  for(int mode=0;mode<8;++mode){
    std::unordered_map<int,float> factors;
    for(int i=0;i<65536;++i)if(!(mode&1)||i%11!=0)factors.emplace(i,float(i%13+1)/14.f);
    auto sample=[](int i,RGBA &c){c={float(i%19)/19.f,.4f,float(i%31)/31.f,float(i%7)/7.f};return true;};
    auto copies=[&](int i){std::vector<int> v;if(mode&2){if(i%64==0)v.push_back(i+1);if(i%64==1)v.push_back(i-1);}return v;};
    auto hidden=[&](int i){return (mode&4)&&i%23==0;};
    auto transform=[](int,const RGBA &before,float f,RGBA &out){for(int c=0;c<4;++c)out[c]=before[c]*(1-f)+.75f*f;return true;};
    PaintResult legacy,compact;
    if(!calculate_paint(factors,sample,copies,hidden,legacy,65536,transform)||
       !calculate_paint(factors,sample,copies,hidden,compact,65536,transform,true))return 33;
    if(!compact.writes.empty()||!legacy.deltas.empty()||compact.deltas.size()!=legacy.writes.size()||
       compact.samples!=legacy.samples||compact.groups!=legacy.groups)return 34;
    for(size_t i=0;i<legacy.writes.size();++i){
      const auto &old=legacy.writes[i];const auto &now=compact.deltas[i];
      if(old.first!=now.first)return 35;
      for(int c=0;c<4;++c)if(now.second[c]!=old.second.after[c]-old.second.before[c])return 36;
    }
  }
  {
    using Cache=blender::ed::sculpt_paint::color::PP07TopologyCache<std::vector<int>>;
    Cache cache;
    int a=0,b=0,calls=0;
    auto load=[&](int i){++calls;return Cache::Entry{{i+1},{i-1,i+1}};};
    cache.bind(&a,33,100);
    auto first=cache.get(17,load);
    auto hit=cache.get(17,load);
    if(calls!=1||first.duplicates!=hit.duplicates||first.neighbors!=hit.neighbors)return 37;
    cache.bind(&a,33,100);
    cache.get(17,load);if(calls!=1)return 38;
    cache.bind(&a,65,100);cache.get(17,load);if(calls!=2)return 39;
    cache.bind(&b,65,100);cache.get(17,load);if(calls!=3)return 40;
    cache.bind(&b,65,101);cache.get(17,load);if(calls!=4)return 41;
    auto big=[&](int){++calls;return Cache::Entry{std::vector<int>(65,1),{}};};
    cache.get(19,big);cache.get(19,big);if(calls!=6)return 42;
    for(int i=0;i<20000;++i){
      auto got=cache.get(i,load);
      if(got.duplicates!=std::vector<int>{i+1}||got.neighbors!=std::vector<int>{i-1,i+1})return 43;
    }
  }
  {
    using blender::ed::sculpt_paint::color::color_project_v04::apply_delta;
    for(int i=0;i<1024;++i){
      RGBA before{float(i%17)/17.f,-0.f,float(i%13)/13.f,1.f},out{},in_place=before;
      double delta[4]={double(i%9)/100.,0.,-.1,-.01};
      if(!apply_delta(before.data(),delta,0.,4,out.data())||
         !apply_delta(in_place.data(),delta,0.,4,in_place.data())||
         std::memcmp(out.data(),in_place.data(),sizeof(RGBA))!=0)return 44;
    }
  }
  /* PP07 parallel dry Paint: independent interior tasks plus serial seams. */
  for(int mode=0;mode<8;++mode){
    blender::ed::sculpt_paint::color::PP01FactorStream factors;
    for(int i=0;i<65536;++i)if(!(mode&1)||i%11!=0)factors.emplace_back(i,float(i%13+1)/14.f);
    auto sample=[](int i,RGBA &c){c={float(i%19)/19.f,.4f,float(i%31)/31.f,float(i%7)/7.f};return true;};
    auto copies=[](int i){std::vector<int> v;if(i%64==0)v.push_back(i+1);if(i%64==1)v.push_back(i-1);return v;};
    auto interior=[](int i){return i%64>1;};
    auto hidden=[&](int i){return (mode&2)&&i%23==0;};
    auto transform=[&](int,const RGBA &before,float f,RGBA &out){for(int c=0;c<4;++c)out[c]=(mode&4)?before[c]:before[c]*(1-f)+.75f*f;return true;};
    auto execute=[](size_t count,const auto &fn){
      std::vector<std::thread> threads;
      for(size_t t=0;t<4;++t)threads.emplace_back([&,t]{for(size_t k=t;k<count;k+=4)fn(k);});
      for(auto &t:threads)t.join();
    };
    PaintResult legacy,parallel;
    if(!calculate_paint(factors,sample,copies,hidden,legacy,65536,transform,true)||
       !calculate_paint_partitioned(factors,sample,copies,hidden,parallel,65536,transform,interior,execute))return 45;
    if(!parallel.writes.empty()||parallel.deltas.size()!=legacy.deltas.size()||
       parallel.samples!=legacy.samples||parallel.groups!=legacy.groups)return 46;
    auto less=[](const auto &a,const auto &b){return a.first<b.first;};
    std::sort(legacy.deltas.begin(),legacy.deltas.end(),less);
    std::sort(parallel.deltas.begin(),parallel.deltas.end(),less);
    if(legacy.deltas!=parallel.deltas)return 47;
    for(size_t i=1;i<parallel.deltas.size();++i)if(parallel.deltas[i-1].first==parallel.deltas[i].first)return 48;
    auto invalid_sample=[&](int i,RGBA &c){if(i==2)return false;return sample(i,c);};
    if(calculate_paint_partitioned(factors,invalid_sample,copies,hidden,parallel,65536,transform,interior,execute))return 49;
    if(calculate_paint_partitioned(factors,sample,copies,hidden,parallel,1,transform,interior,execute))return 50;
  }
  /* PP07B grid-owned parallel Paint: realistic grid boundary pairs,
   * compare every local delta to the serial kernel, including missing factors. */
  for(int mode=0;mode<8;++mode){
    constexpr int side=33,area=side*side,grids=64;
    blender::ed::sculpt_paint::color::PP01FactorStream factors;
    for(int i=0;i<area*grids;++i)if(!(mode&1)||i%11!=0)
      factors.emplace_back(i,float(i%13+1)/14.f);
    auto sample=[=](int i,RGBA &c){if(i<0||i>=area*grids)return false;c={float(i%19)/19.f,.4f,float(i%31)/31.f,float(i%7)/7.f};return true;};
    auto copies=[=](int i){
      std::vector<int> v;
      const int g=i/area,x=i%side;
      if(x==0&&(g&1))v.push_back(i-area+side-1);
      if(x==side-1&&!(g&1))v.push_back(i+area-side+1);
      return v;
    };
    auto hidden=[&](int i){return (mode&2)&&i%23==0;};
    auto transform=[&](int,const RGBA &before,float f,RGBA &out){for(int c=0;c<4;++c)out[c]=(mode&4)?before[c]:before[c]*(1-f)+.75f*f;return true;};
    auto gs=[&](int g,int local,RGBA &c){return sample(g*area+local,c);};
    auto gh=[&](int g,int local){return hidden(g*area+local);};
    auto execute=[](size_t count,const auto &fn){
      std::vector<std::thread> threads;
      for(size_t t=0;t<4;++t)threads.emplace_back([&,t]{for(size_t k=t;k<count;k+=4)fn(k);});
      for(auto &t:threads)t.join();
    };
    PaintResult legacy;
    GridPaintResult grid;
    if(!calculate_paint(factors,sample,copies,hidden,legacy,area*grids,transform,true)||
       !calculate_paint_grids(factors,side,sample,copies,hidden,transform,gs,gh,grid,area*grids,execute))return 51;
    if(grid.samples!=legacy.samples||grid.groups!=legacy.groups||grid.changed!=legacy.deltas.size())return 52;
    std::vector<std::pair<int,RGBA>> flat;
    for(const auto &g:grid.grids)for(const auto &d:g.deltas)flat.emplace_back(g.index*area+d.first,d.second);
    flat.insert(flat.end(),grid.boundary.deltas.begin(),grid.boundary.deltas.end());
    auto less=[](const auto &a,const auto &b){return a.first<b.first;};
    std::sort(flat.begin(),flat.end(),less);std::sort(legacy.deltas.begin(),legacy.deltas.end(),less);
    if(flat!=legacy.deltas)return 53;
    if(calculate_paint_grids(factors,side,sample,copies,hidden,transform,gs,gh,grid,1,execute))return 54;
    auto bad_sample=[&](int g,int local,RGBA &c){return g==0&&local==34?false:gs(g,local,c);};
    if(calculate_paint_grids(factors,side,sample,copies,hidden,transform,bad_sample,gh,grid,area*grids,execute))return 55;
  }
  {
    using namespace blender::ed::sculpt_paint::color::color_project_v04;
    float source[9*9][4],patch[9*9][4];
    for(int i=0;i<81;++i)for(int c=0;c<4;++c)source[i][c]=float(i+c)/100.f;
    std::vector<std::pair<int,RGBA>> points{{20,{.1f,0.f,-.02f,0.f}},{40,{0.f,.2f,0.f,-.01f}}};
    for(bool tight:{false,true}){
      Bounds b;
      if(!affected_bounds(9,9,points,b,tight))return 56;
      if(tight&&(b.x0!=2||b.y0!=2||b.x1!=4||b.y1!=4))return 57;
      if(!stage_direct_patch(source,9,b,points,patch))return 58;
      int width=b.x1-b.x0+1;
      for(int y=b.y0;y<=b.y1;++y)for(int x=b.x0;x<=b.x1;++x){
        float expected[4];std::memcpy(expected,source[y*9+x],sizeof(expected));
        for(const auto &p:points)if(p.first==y*9+x){
          double d[4];for(int c=0;c<4;++c)d[c]=double(p.second[c]);
          if(!apply_delta(expected,d,0.,4,expected))return 59;
        }
        if(std::memcmp(expected,patch[(y-b.y0)*width+x-b.x0],sizeof(expected)))return 60;
      }
    }
    Bounds invalid{0,0,9,8};
    if(stage_direct_patch(source,9,invalid,points,patch))return 61;
    Bounds valid{0,0,8,8};
    source[20][0]=std::numeric_limits<float>::quiet_NaN();
    if(stage_direct_patch(source,9,valid,points,patch))return 62;
  }
  {
    using Cache=blender::ed::sculpt_paint::color::PP07TopologyCache<std::vector<int>>;
    Cache cache;int token=0,calls=0;cache.bind(&token,33,64);
    auto load=[&](int i){++calls;return Cache::Entry{{i+1},{i-1,i+1}};};
    if(cache.get_duplicates(17,load)!=std::vector<int>{18}||
       cache.get_neighbors(17,load)!=std::vector<int>{16,18}||calls!=1)return 63;
  }
  {
    using namespace blender::ed::sculpt_paint::color::color_project_v04;
    /* Check signed zeros, cancellation, normal and subnormal values, and
     * independent SSE2/scalar final staging. */
    uint32_t rng=0x2487123u;
    auto random=[&](){rng=rng*1664525u+1013904223u;return rng;};
    for(int k=0;k<20000;++k){
      float before[4],delta[4],scalar[4],simd[4],expected[4];
      double d[4];
      for(int c=0;c<4;++c){
        before[c]=float(int(random()%200000)-100000)/65536.f;
        delta[c]=float(int(random()%200000)-100000)/65536.f;
        if(k%11==0)before[c]=-0.f;
        if(k%13==0)delta[c]=-0.f;
        if(k%17==0)delta[c]=-before[c];
        if(k%19==0)delta[c]=std::numeric_limits<float>::denorm_min();
        d[c]=double(delta[c]);
      }
      if(!apply_delta(before,d,0.,4,expected)||
         !apply_direct_rgba(before,delta,scalar,false)||
         !apply_direct_rgba(before,delta,simd,true))return 64;
      if(std::memcmp(expected,scalar,sizeof(expected))||std::memcmp(expected,simd,sizeof(expected)))return 65;
    }
    float source[81][4],patch[81][4];
    for(int i=0;i<81;++i)for(int c=0;c<4;++c)source[i][c]=float(i+c)/100.f;
    float original[81][4];std::memcpy(original,source,sizeof(source));
    std::vector<std::pair<int,RGBA>> points{{20,{.1f,0.f,-.02f,0.f}},{40,{0.f,.2f,0.f,-.01f}}};
    for(bool simd:{false,true}){
      auto values=points;Bounds b;
      if(!affected_bounds(9,9,points,b,true)||
         !stage_direct_patch(source,9,b,points,patch)||
         !prepare_direct_values(source,9,b,values,simd))return 66;
      for(const auto &p:values){
        const int x=p.first%9,y=p.first/9;
        if(std::memcmp(p.second.data(),patch[(y-b.y0)*(b.x1-b.x0+1)+x-b.x0],sizeof(float[4])))return 67;
      }
      if(std::memcmp(source,original,sizeof(source)))return 68;
      source[21][0]=std::numeric_limits<float>::quiet_NaN();
      if(prepare_direct_values(source,9,b,values,simd))return 69;
      std::memcpy(source,original,sizeof(source));
    }
  }
  /* PP07D: compare resident/cold fused factor consumption with serial Paint.
   * Include seam groups across cold/warm grid boundaries, sparse factors,
   * NaNs in factors (filtered by collection), protection, and no-op blends. */
  for(int mode=0;mode<16;++mode){
    constexpr int side=33,area=side*side,grids=32;
    const float strength=.63f;
    using Stream=blender::ed::sculpt_paint::color::PP01FactorStream;
    Stream full,serial;
    auto raw=[=](int i){
      if((mode&1)&&i%7==0)return 0.f;
      if(i%97==0)return std::numeric_limits<float>::quiet_NaN();
      return float(i%37+1)/31.f;
    };
    auto sample=[=](int i,RGBA &rgba){
      if(i<0||i>=area*grids)return false;
      rgba={float(i%19)/19.f,.4f,float(i%31)/31.f,float(i%7)/7.f};return true;
    };
    auto copies=[=](int i){
      std::vector<int> v;const int g=i/area,x=i%side;
      if(x==0&&(g&1))v.push_back(i-area+side-1);
      if(x==side-1&&!(g&1))v.push_back(i+area-side+1);
      return v;
    };
    auto hidden=[=](int i){return (mode&2)&&i%23==0;};
    auto transform=[=](int,const RGBA &b,float f,RGBA &out){
      for(int c=0;c<4;++c){out[c]=(mode&4)?b[c]:b[c]*(1-f)+.75f*f;}
      return true;
    };
    for(int i=0;i<area*grids;++i){
      const float f=std::clamp(raw(i)*strength,0.f,1.f);
      if(std::isfinite(f)&&f>0)full.emplace_back(i,f);
    }
    PaintResult legacy,rest;
    if(!calculate_paint(full,sample,copies,hidden,legacy,area*grids,transform,true))return 70;
    std::vector<std::pair<int,RGBA>> flat;
    size_t interiors=0;
    /* Parallel independent grid jobs, then deliberately merge reverse order.
     * Each task owns its output and only reads the immutable source. */
    struct Partial { GridPaintResult::Grid out;Stream serial;bool ok=false; };
    std::vector<Partial> parts(grids);
    std::vector<std::thread> threads;
    for(int t=0;t<4;++t)threads.emplace_back([&,t]{
      for(int g=t;g<grids;g+=4){
        const bool resident=!(mode&8)||g%3!=0;
        auto factor=[&](int i){return raw(g*area+i);};
        auto color=[&](int i,RGBA &c){return resident&&sample(g*area+i,c);};
        auto protect=[&](int i){return hidden(g*area+i);};
        auto &p=parts[g];
        p.ok=collect_paint_grid(g,side,strength,resident,factor,color,protect,transform,p.out,p.serial);
      }
    });
    for(auto &t:threads)t.join();
    for(int g=grids-1;g>=0;--g){
      const auto &p=parts[g];
      if(!p.ok)return 71;
      serial.insert(serial.end(),p.serial.begin(),p.serial.end());
      interiors+=p.out.samples;
      for(const auto &d:p.out.deltas)flat.emplace_back(g*area+d.first,d.second);
    }
    serial.finalize();
    if(!calculate_paint(serial,sample,copies,hidden,rest,area*grids-interiors,transform,true))return 72;
    if(interiors+rest.samples!=legacy.samples||interiors+rest.groups!=legacy.groups)return 73;
    flat.insert(flat.end(),rest.deltas.begin(),rest.deltas.end());
    auto less=[](const auto &a,const auto &b){return a.first<b.first;};
    std::sort(flat.begin(),flat.end(),less);std::sort(legacy.deltas.begin(),legacy.deltas.end(),less);
    if(flat!=legacy.deltas)return 74;
    if(serial.size()>=full.size())return 75;
    GridPaintResult::Grid bad;
    auto all=[](int){return 1.f;};
    auto invalid=[](int,RGBA &c){c={0.f,0.f,std::numeric_limits<float>::quiet_NaN(),1.f};return true;};
    auto nohide=[](int){return false;};
    if(collect_paint_grid(0,side,strength,true,all,invalid,nohide,transform,bad,serial))return 76;
    if(collect_paint_grid(std::numeric_limits<int>::max(),side,strength,false,all,invalid,nohide,transform,bad,serial))return 77;
  }
  /* Audit: differential graph reduction over immutable groups, two rings,
   * duplicate first-ring representatives, protected groups, and compact deltas. */
  for(int mode=0;mode<8;++mode){
    constexpr int width=96,total=width*width;
    std::unordered_map<int,float> factors;
    for(int i=0;i<total;++i)if(!(mode&1)||i%11!=0)factors.emplace(i,float(i%17+1)/18.f);
    auto sample=[=](int i,RGBA &rgba){
      if(i<0||i>=total)return false;
      rgba={float(i%31)/31.f,float(i%19)/19.f,.42f,i%17?1.f:-0.f};return true;
    };
    auto copies=[=](int i){
      if(mode&2){if(i%width==0)return std::vector<int>{i+1};if(i%width==1)return std::vector<int>{i-1};}
      return std::vector<int>{};
    };
    auto neighbors=[=](int i){
      std::vector<int> ns;for(int d:{-width,-1,1,width})if(i+d>=0&&i+d<total){ns.push_back(i+d);ns.push_back(i+d);}
      return ns;
    };
    auto hidden=[=](int i){return (mode&4)&&i%23==0;};
    auto weight=[=](int a,int b){return 1./(1+std::abs(a-b));};
    Result reference,actual;
    flag("BLENDER_PP_CONTIGUOUS_SOURCE_V01",true);
    flag("BLENDER_PP07_AUDIT_RING_V01",false);
    if(!calculate(factors,sample,copies,neighbors,hidden,reference,weight,true,total,{},true,true))return 79;
    flag("BLENDER_PP07_AUDIT_RING_V01",true);
    GraphExecute execute=[](size_t count,const std::function<void(size_t)> &fn){
      std::vector<std::thread> threads;
      for(size_t t=0;t<4;++t)threads.emplace_back([&,t]{for(size_t k=t;k<count;k+=4)fn(k);});
      for(auto &t:threads)t.join();
    };
    if(!calculate(factors,sample,copies,neighbors,hidden,actual,weight,true,total,{},true,true,true,execute))return 80;
    if(!actual.parallel_batches||actual.sampled_count!=reference.sampled_count||actual.groups!=reference.groups||
       actual.compact_deltas.size()!=reference.delta_stream.size()||!actual.delta_stream.empty()||
       !actual.source.empty()||!actual.writes.empty())return 81;
    for(size_t k=0;k<actual.compact_deltas.size();++k){
      const auto &p=actual.compact_deltas[k];const auto &q=reference.delta_stream[k];
      RGBA expected;for(int c=0;c<4;++c)expected[c]=q.second.after[c]-q.second.before[c];
      if(p.first!=q.first||std::memcmp(p.second.data(),expected.data(),sizeof(RGBA)))return 82;
    }
    auto invalid=[](int,int){return std::numeric_limits<double>::quiet_NaN();};
    if(calculate(factors,sample,copies,neighbors,hidden,actual,invalid,true,total,{},true,true,true,execute))return 83;
    flag("BLENDER_PP07_AUDIT_RING_V01",false);
  }
  /* PP08: warm singleton interiors and mixed cold/seam residuals.
   * Test exact delta bytes, hidden intermediate paths, independent workers,
   * support bounds, scratch limits and invalid input rejection. */
  {
    namespace pp08=blender::ed::sculpt_paint::color::pp08;
    namespace smear_math=blender::ed::sculpt_paint::color::smear_v03_math;
    /* Prepared Smear weight must match original bits for degenerate and
     * varied finite vectors, before testing the complete delta reduction. */
    for(int k=0;k<4096;++k){
      std::array<double,3> m={double(k%23-11)*.13,double(k%17-8)*.21,double(k%7-3)*.07};
      std::array<double,3> n={double(k%9-4)*.17,double(k%11-5)*.11,double(k%13-6)*.23};
      if(k%31==0)n={0.,0.,0.};
      if(k%37==0)m={0.,0.,0.};
      if(k%41==0)n[1]=std::numeric_limits<double>::quiet_NaN();
      if(k%43==0)m[2]=std::numeric_limits<double>::infinity();
      const smear_math::PreparedWeight prepared(m,n);
      for(int j=0;j<12;++j){
        std::array<double,3> e={double(j-5)*.17,double((k+j)%19-9)*.13,double((k+2*j)%7-3)*.27};
        if(j==0)e={0.,0.,0.};
        if(j==11)e[0]=std::numeric_limits<double>::infinity();
        const double a=smear_math::weight(m,e,n),b=prepared(e);
        if(std::memcmp(&a,&b,sizeof(double))){
          std::cerr<<"PP10 prepared mismatch k="<<k<<" j="<<j<<" original="<<std::hexfloat<<a
                   <<" prepared="<<b<<" motion="<<m[0]<<","<<m[1]<<","<<m[2]
                   <<" normal="<<n[0]<<","<<n[1]<<","<<n[2]<<" edge="<<e[0]<<","<<e[1]<<","<<e[2]<<"\n";
          return 106;
        }
      }
    }
    flag("BLENDER_PP_DENSE_GRAPH_V01",true);
    flag("BLENDER_PP_CONTIGUOUS_SOURCE_V01",true);
    flag("BLENDER_PP07_AUDIT_RING_V01",true);
    GraphExecute parallel=[](size_t count,const std::function<void(size_t)> &fn){
      std::vector<std::thread> threads;
      for(size_t t=0;t<4;++t)threads.emplace_back([&,t]{for(size_t k=t;k<count;k+=4)fn(k);});
      for(auto &t:threads)t.join();
    };
    GraphExecute serial=[](size_t count,const std::function<void(size_t)> &fn){
      for(size_t k=0;k<count;++k)fn(k);
    };
    for(int mode=0;mode<32;++mode){
      const int side=(mode&16)?65:17,area=side*side,grids=8,total=area*grids;
      const bool two_ring=mode&1;
      std::unordered_map<int,float> factors;
      for(int i=total-1;i>=0;--i){
        if((mode&2)&&i%7==0)continue;
        factors.emplace(i,float(i%37+1)/31.f);
      }
      auto sample=[=](int i,RGBA &rgba){
        if(i<0||i>=total)return false;
        rgba={i%37?float(i%31)/31.f:-0.f,
              i%13?float(i%19)/19.f:std::numeric_limits<float>::denorm_min(),
              float(i%23)/23.f,i%17?1.f:-0.f};
        return true;
      };
      auto copies=[=](int i){
        const int g=i/area,x=i%side;
        if(x==0&&(g&1))return std::vector<int>{i-area+side-1};
        if(x==side-1&&!(g&1))return std::vector<int>{i+area-side+1};
        return std::vector<int>{};
      };
      auto neighbors=[=](int i){
        std::vector<int> out;
        auto add=[&](int p){
          const int x=p%side,y=(p%area)/side;
          if(y>0)out.push_back(p-side);
          if(y<side-1)out.push_back(p+side);
          if(x>0)out.push_back(p-1);
          if(x<side-1)out.push_back(p+1);
        };
        add(i);
        for(int p:copies(i))add(p);
        return out;
      };
      auto hidden=[=](int i){return (mode&4)&&(i%11==0||i%29==0);};
      auto resident=[=](int g){return !(mode&8)||g%3!=0;};
      auto direct_sample=[=](int i,RGBA &rgba){
        return i>=0&&i<total&&resident(i/area)&&sample(i,rgba);
      };
      auto weight=[=](int i,int j){
        if(!two_ring)return 1.;
        const double dx=double(j%side-i%side),dy=double((j%area)/side-(i%area)/side);
        return smear_math::weight({.65,-.13,.22},{dx,dy,.03*(j%13-i%13)},{.07,-.12,1.});
      };
      Result reference,actual,again;
      const size_t max_source=size_t(total)*2;
      if(!calculate(factors,sample,copies,neighbors,hidden,reference,weight,two_ring,
                    max_source,{},true,true,true,parallel))return 84;
      pp08::Stats stats,again_stats;
      if(!pp08::calculate(factors,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,actual,stats,parallel,true,parallel))return 85;
      blender::ed::sculpt_paint::color::PP01FactorStream stream;
      for(const auto &entry:factors)stream.emplace_back(entry.first,entry.second);
      stream.finalize();
      if(!pp08::calculate(stream,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,again,again_stats,serial,false,serial,true))return 86;
      stream.emplace_back(stream.front());
      if(pp08::calculate(stream,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,again,again_stats,serial,false,serial,true))return 97;
      stream.pop_back();
      if(!pp08::calculate(stream,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,again,again_stats,parallel,true,parallel,true))return 98;
      if(!again_stats.work_waves||again_stats.work_peak_bytes>8192*sizeof(pp08::Work)||
         (two_ring&&(!again.pp08h_neighbor_hits||!again.pp08h_neighbor_misses)))return 99;
      if(again_stats.roots>8192&&again_stats.work_waves<2)return 100;
      if(!stats.roots||!stats.residual||!stats.batches||stats.roots+stats.residual!=factors.size()||
         actual.sampled_count<reference.sampled_count||actual.sampled_count>max_source||
         stats.retained_bytes>8ull*1024*1024||actual.compact_deltas.size()!=reference.compact_deltas.size())return 87;
      auto less=[](const auto &a,const auto &b){return a.first<b.first;};
      for(auto *result:{&reference,&actual,&again})std::sort(result->compact_deltas.begin(),result->compact_deltas.end(),less);
      if(again.compact_deltas.size()!=reference.compact_deltas.size())return 88;
      for(size_t k=0;k<actual.compact_deltas.size();++k){
        const auto &expected=reference.compact_deltas[k];const auto &p=actual.compact_deltas[k];const auto &q=again.compact_deltas[k];
        if(p.first!=expected.first||q.first!=expected.first||
           std::memcmp(p.second.data(),expected.second.data(),sizeof(RGBA))||
           std::memcmp(q.second.data(),expected.second.data(),sizeof(RGBA))||
           (k&&actual.compact_deltas[k-1].first==p.first)){
          std::cerr<<"PP08 mismatch mode="<<mode<<" index="<<expected.first<<"\n";return 89;
        }
      }
      if(two_ring){
        auto fast_weight=[=,previous=-1,prepared=smear_math::PreparedWeight{}](int i,int j) mutable {
          const double dx=double(j%side-i%side),dy=double((j%area)/side-(i%area)/side);
          if(previous!=i){
            prepared=smear_math::PreparedWeight({.65,-.13,.22},{.07,-.12,1.});
            previous=i;
          }
          return prepared({dx,dy,.03*(j%13-i%13)});
        };
        Result fast;pp08::Stats fast_stats;
        const pp08::Options options{true,0,false,true,true};
        if(!pp08::calculate(stream,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                            fast_weight,true,max_source,fast,fast_stats,parallel,true,parallel,false,&options))return 107;
        std::sort(fast.compact_deltas.begin(),fast.compact_deltas.end(),less);
        if(fast.compact_deltas.size()!=reference.compact_deltas.size())return 108;
        for(size_t k=0;k<fast.compact_deltas.size();++k){
          const auto &p=fast.compact_deltas[k];const auto &q=reference.compact_deltas[k];
          if(p.first!=q.first||std::memcmp(p.second.data(),q.second.data(),sizeof(RGBA)))return 109;
        }
      }
      /* PP09 isolated options, exact per-index output. */
      for(size_t wave:{size_t(0),size_t(8192),size_t(32768),size_t(131072),size_t(1),size_t(2)}){
        for(int variant=0;variant<4;++variant){
          pp08::Options options{bool(variant&1),wave<=2?size_t(0):wave,bool(variant&2),wave==1||wave==2,wave==2};
          Result isolated;pp08::Stats isolated_stats;
          if(!pp08::calculate(stream,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                              weight,two_ring,max_source,isolated,isolated_stats,parallel,wave==2,parallel,false,&options))return 101;
          if(wave&&isolated_stats.work_peak_bytes>(wave<=2?size_t(131072):wave)*sizeof(pp08::Work))return 102;
          if(!options.cache&&(isolated.pp08h_neighbor_hits||isolated.pp08h_neighbor_misses))return 103;
          std::sort(isolated.compact_deltas.begin(),isolated.compact_deltas.end(),less);
          if(isolated.compact_deltas.size()!=reference.compact_deltas.size())return 104;
          for(size_t k=0;k<isolated.compact_deltas.size();++k){
            const auto &p=isolated.compact_deltas[k];const auto &q=reference.compact_deltas[k];
            if(p.first!=q.first||std::memcmp(p.second.data(),q.second.data(),sizeof(RGBA)))return 105;
          }
        }
      }
      /* PP10 high-low-high adaptive dab sequence: a smaller stroke must
       * reuse capacity, not shrink it, and every output stays exact. */
      if(mode==16||mode==17){
        pp08::scratch()=pp08::Scratch{};
        const pp08::Options stable{false,0,false,true,true};
        auto small=stream;
        small.resize(2048);
        size_t high_capacity=0;
        for(int pass=0;pass<3;++pass){
          const auto &input=pass==1?small:stream;
          Result expected,reused;pp08::Stats reuse_stats;
          std::unordered_map<int,float> reference_input;
          for(const auto &entry:input)reference_input.emplace(entry.first,entry.second);
          if(!calculate(reference_input,sample,copies,neighbors,hidden,expected,weight,two_ring,
                        max_source,{},true,true,true,parallel))return 110;
          if(!pp08::calculate(input,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                              weight,two_ring,max_source,reused,reuse_stats,parallel,true,parallel,false,&stable))return 111;
          if(pass==0){
            if(reuse_stats.stable_grows!=1||reuse_stats.stable_reuses!=0)return 112;
            high_capacity=reuse_stats.work_peak_bytes;
          }else if(reuse_stats.stable_reuses!=1||reuse_stats.stable_grows!=0||
                   reuse_stats.work_peak_bytes!=high_capacity)return 113;
          std::sort(expected.compact_deltas.begin(),expected.compact_deltas.end(),less);
          std::sort(reused.compact_deltas.begin(),reused.compact_deltas.end(),less);
          if(expected.compact_deltas.size()!=reused.compact_deltas.size())return 114;
          for(size_t k=0;k<expected.compact_deltas.size();++k){
            const auto &a=expected.compact_deltas[k];const auto &b=reused.compact_deltas[k];
            if(a.first!=b.first||std::memcmp(a.second.data(),b.second.data(),sizeof(RGBA)))return 115;
          }
        }
        pp08::scratch()=pp08::Scratch{};
      }
      /* Invalid global budget, index, factor and missing resident inputs. */
      if(pp08::calculate(factors,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,1,actual,stats,parallel))return 90;
      if(!actual.compact_deltas.empty())return 91;
      auto cold=[](int){return false;};
      if(pp08::calculate(factors,side,grids,cold,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,actual,stats,parallel))return 92;
      factors[-1]=1.f;
      if(pp08::calculate(factors,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,actual,stats,parallel))return 93;
      factors.erase(-1);
      factors[0]=std::numeric_limits<float>::quiet_NaN();
      if(pp08::calculate(factors,side,grids,resident,direct_sample,sample,copies,neighbors,hidden,
                          weight,two_ring,max_source,actual,stats,parallel))return 94;
    }
    /* Hidden first ring blocks second-ring reachability; invalid hidden
     * neighbors themselves must still be rejected. */
    constexpr int side=9,i=4*side+4;
    std::unordered_map<int,float> one{{i,1.f}};
    auto resident=[](int){return true;};
    auto copies=[](int){return std::vector<int>{};};
    auto neighbors=[=](int p){return std::vector<int>{p-side,p+side,p-1,p+1};};
    auto hidden=[=](int p){return p==i-side||p==i-1||p==i+1||p==i+side;};
    auto sample=[=](int p,RGBA &c){c={float(p%9)/9.f,.2f,.4f,1.f};return p!=i-2*side;};
    pp08::Stats stats;Result actual;
    if(!pp08::calculate(one,side,1,resident,sample,sample,copies,neighbors,hidden,
                        UnitWeight{},true,81,actual,stats,parallel)||!actual.compact_deltas.empty())return 95;
    auto bad=[=](int p,RGBA &c){c={.1f,.2f,.4f,1.f};return p!=i-side;};
    if(pp08::calculate(one,side,1,resident,bad,bad,copies,neighbors,hidden,
                        UnitWeight{},true,81,actual,stats,parallel))return 96;
  }
  std::cout<<"PP10_PREPARED_SMEAR_REFERENCE_PASS\n";
  std::cout<<"PP09_OPTIONS_REFERENCE_PASS\n";
  std::cout<<"PP08_GI_REFERENCE_PASS\n";
  std::cout<<"PP08_STENCIL_REFERENCE_PASS\n";
  std::cout<<"PP07_AUDIT_REFERENCE_PASS\n";
  std::cout<<"PP07D_REFERENCE_PASS\n";
  std::cout<<"PP07C_REFERENCE_PASS\n";
  std::cout<<"PP07B_REFERENCE_PASS\n";
  std::cout<<"PP07_REFERENCE_PASS\n";
  std::cout<<"PP06_REFERENCE_PASS\n";
}
