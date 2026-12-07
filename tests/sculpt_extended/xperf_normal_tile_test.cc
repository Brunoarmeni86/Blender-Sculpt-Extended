/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_xperf_normal_tile.hh"
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>
#include <vector>
using V=std::array<float,3>;
using blender::bke::xperf::normal_tile;
static void ck(bool b){if(!b)std::abort();}
static V sum(V a,V b,V c,V d){V r{};for(auto q:{a,b,c,d})for(int k=0;k<3;++k)r[k]+=q[k];for(float &v:r)v*=0.25f;return r;}
int main(){
  std::mt19937 rng(42);uint64_t points=0,quads=0,tiles=0;
  for(int s:{5,6,9,17,18,33,65,129,257,513}){
    int q=s-1;std::vector<V> src(q*q);std::vector<unsigned char> seen(s*s);
    for(auto &v:src)for(float &f:v)f=float(int(rng()%2001)-1000)*0.001f;
    for(int y=2;y<s-2;y+=16)for(int x=2;x<s-2;x+=16){
      int w=std::min(16,s-2-x),h=std::min(16,s-2-y);int calls=0;
      ck(normal_tile<V>(s,x,y,w,h,[&](int a,int b){ck(a>=0&&a<q&&b>=0&&b<q);++calls;return src[b*q+a];},sum,[&](int a,int b,V v){
        ck(a>=2&&a<s-2&&b>=2&&b<s-2&&!seen[b*s+a]++);
        V ref=sum(src[b*q+a],src[b*q+a-1],src[(b-1)*q+a-1],src[(b-1)*q+a]);
        ck(std::memcmp(v.data(),ref.data(),3*sizeof(float))==0);++points;
      }));ck(calls==(w+1)*(h+1));quads+=calls;++tiles;
    }
    for(int y=0;y<s;++y)for(int x=0;x<s;++x)ck(bool(seen[y*s+x])==(x>=2&&y>=2&&x<s-2&&y<s-2));
  }
  auto q=[](int,int){std::abort();return V{};};auto emit=[](int,int,V){std::abort();};
  ck(!normal_tile<V>(4,2,2,1,1,q,sum,emit));ck(!normal_tile<V>(33,1,2,16,16,q,sum,emit));
  ck(!normal_tile<V>(33,16,2,16,16,q,sum,emit));ck(!normal_tile<V>(33,2,2,17,1,q,sum,emit));
  std::cout<<"PASS points="<<points<<" tiles="<<tiles<<" quad_calls="<<quads<<" scalar_calls="<<points*4<<'\n';
}
