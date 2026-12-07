/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP02-N1: synthetic regular-grid derived tile cache. Not Blender normals. */
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
using U = uint64_t;
constexpr int T = 16, S = 65, D = (S+T-1)/T;
struct Vec { int x,y,z; bool operator==(const Vec &b)const{return x==b.x&&y==b.y&&z==b.z;} };
static void ck(bool v){if(!v)std::abort();}
struct Source {
  std::array<int,S*S> h{};
  std::array<U,D*D> versions{};
  U epoch=1;
  int get(int x,int y)const{return h[y*S+x];}
  void edit(int x,int y,int z){ck(versions[(y/T)*D+x/T]!=std::numeric_limits<U>::max());h[y*S+x]=z;++versions[(y/T)*D+x/T];}
  Vec normal(int x,int y)const{
    // Integer slope proxy; not normal_quad_v3 or Blender seam averaging.
    return {get(std::max(0,x-1),y)-get(std::min(S-1,x+1),y),
            get(x,std::max(0,y-1))-get(x,std::min(S-1,y+1)),2};
  }
};
struct Key {
  U epoch=0;
  std::array<U,9> v{};
  bool operator==(const Key &b)const{return epoch==b.epoch&&v==b.v;}
};
static Key key(const Source&s,int tx,int ty){
  Key k;k.epoch=s.epoch;int i=0;
  for(int y=ty-1;y<=ty+1;++y)for(int x=tx-1;x<=tx+1;++x){
    if(x>=0&&x<D&&y>=0&&y<D)k.v[i]=s.versions[y*D+x];
    ++i;
  }
  return k;
}
template<size_t C> struct Cache {
  static_assert(C>0);
  struct Tile {int id=-1;Key key{};std::array<Vec,T*T> data{};U stamp=0;};
  std::array<Tile,C> tiles{};
  U clock=0,hits=0,misses=0;
  Vec get(const Source&s,int x,int y){
    ck(x>=0&&x<S&&y>=0&&y<S&&clock!=std::numeric_limits<U>::max());
    int tx=x/T,ty=y/T,id=ty*D+tx;Key k=key(s,tx,ty);Tile*slot=nullptr;
    for(auto &t:tiles)if(t.id==id){slot=&t;break;}
    if(slot&&slot->key==k){++hits;}
    else{
      ++misses;
      if(!slot)slot=&*std::min_element(tiles.begin(),tiles.end(),[](const Tile&a,const Tile&b){return a.stamp<b.stamp;});
      for(int j=0;j<T&&ty*T+j<S;++j)for(int i=0;i<T&&tx*T+i<S;++i)
        slot->data[j*T+i]=s.normal(tx*T+i,ty*T+j);
      slot->key=k;slot->id=id;
    }
    slot->stamp=++clock;return slot->data[(y%T)*T+x%T];
  }
};
int main(){
  Source s;for(int y=0;y<S;++y)for(int x=0;x<S;++x)s.edit(x,y,(x*x+y*7)%97);
  Cache<4> c;
  for(int y=0;y<S;++y)for(int x=0;x<S;++x)ck(c.get(s,x,y)==s.normal(x,y));
  std::cout<<"full grid parity PASS\n";
  Cache<4> a;ck(a.get(s,15,7)==s.normal(15,7));ck(a.get(s,60,60)==s.normal(60,60));
  U m=a.misses;s.edit(16,7,999);ck(a.get(s,15,7)==s.normal(15,7));ck(a.misses==m+1);
  ck(a.get(s,60,60)==s.normal(60,60));ck(a.misses==m+1);
  std::cout<<"halo invalidation and distant reuse PASS\n";
  m=a.misses;++s.epoch;ck(a.get(s,60,60)==s.normal(60,60));ck(a.misses==m+1);
  std::cout<<"epoch invalidation PASS\n";
  Cache<1> b;ck(b.get(s,0,0)==s.normal(0,0));ck(b.get(s,64,64)==s.normal(64,64));ck(b.get(s,0,0)==s.normal(0,0));ck(b.misses==3);
  std::cout<<"eviction and partial edge tiles PASS\n";
  U seed=42;for(int i=0;i<20000;++i){seed=seed*6364136223846793005ULL+1;int x=(seed>>32)%S;seed=seed*6364136223846793005ULL+1;int y=(seed>>32)%S;if(i%5==0)s.edit(x,y,i%101);ck(c.get(s,x,y)==s.normal(x,y));}
  std::cout<<"20000 mixed accesses PASS; hits="<<c.hits<<" misses="<<c.misses<<" cache_bytes="<<sizeof(c)<<"\n";
}
