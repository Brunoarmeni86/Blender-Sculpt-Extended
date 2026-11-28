/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_factor_stream_v01.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_local_v04.hh"
#include <random>
#include <iostream>
using namespace blender::ed::sculpt_paint::color;
using namespace color_local_v04;
int main(){
 std::mt19937 rng(42);
 for(int mode=0;mode<4;++mode){
  for(int n:{64,4096,65536}){
   PP01FactorStream stream;
   std::unordered_map<int,float> map;
   std::vector<std::pair<int,float>> input;
   for(int i=0;i<n;++i){
    if(mode==2&&i%7==0)continue;
    input.emplace_back(i,float(i%13+1)/14.f);
    if(i%11==0)input.emplace_back(i,.99f);
   }
   if(mode!=0)std::shuffle(input.begin(),input.end(),rng);
   for(auto e:input){stream.push_back(e);map.emplace(e);}
   stream.finalize();
   if(stream.size()!=map.size())return 1;
   for(auto e:map){auto it=stream.find(e.first);if(it==stream.end()||it->second!=e.second)return 2;}
   if(stream.find(-1)!=stream.end()||stream.find(n)!=stream.end())return 3;
   auto sample=[](int i,RGBA &v){v={float(i%17)/17.f,.2f,.4f,1.f};return true;};
   auto duplicates=[&](int i){std::vector<int> v;if(i%16==0&&i+1<n)v.push_back(i+1);if(i%16==1)v.push_back(i-1);return v;};
   auto hidden=[&](int i){return mode==3&&i%19==0;};
   auto transform=[](int,const RGBA &a,float f,RGBA &b){b=a;b[0]=a[0]*(1-f)+f;return true;};
   PaintResult a,b;
   if(!calculate_paint(map,sample,duplicates,hidden,a,size_t(n),transform)||
      !calculate_paint(stream,sample,duplicates,hidden,b,size_t(n),transform))return 4;
   auto sort=[](PaintResult &r){std::sort(r.writes.begin(),r.writes.end(),[](auto &x,auto &y){return x.first<y.first;});};
   sort(a);sort(b);
   if(a.samples!=b.samples||a.groups!=b.groups||a.writes.size()!=b.writes.size())return 5;
   for(size_t i=0;i<a.writes.size();++i){
    auto &x=a.writes[i];auto &y=b.writes[i];
    if(x.first!=y.first||x.second.before!=y.second.before||x.second.after!=y.second.after)return 6;
   }
  }
 }
 std::cout<<"PP01_REFERENCE_PASS\n";
}
