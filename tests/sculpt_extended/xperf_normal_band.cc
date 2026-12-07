/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP02-N3A: isolated exact two-ring retention model; no native authority. */
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <random>
#include <vector>
using U = uint64_t;
using Bits = std::array<uint32_t, 3>;
static void ck(bool b) { if (!b) std::abort(); }
static bool mul(U a, U b, U &out) {
  if (b && a > std::numeric_limits<U>::max()/b) return false;
  out = a*b; return true;
}
struct Layout {
  U side=0, area=0, band=0;
  bool init(U s) {
    U a;
    if (!s || !mul(s,s,a)) return false;
    side=s; area=a; band=s<=4?a:a-(s-4)*(s-4); return true;
  }
  bool index(U x,U y,U &i) const {
    if(x>=side||y>=side) return false;
    if(side<=4||y<2) {i=y*side+x;return true;}
    if(y>=side-2) {i=band-(side-y)*side+x;return true;}
    if(x<2) {i=2*side+(y-2)*4+x;return true;}
    if(x>=side-2) {i=2*side+(y-2)*4+2+x-(side-2);return true;}
    return false;
  }
};
struct Scope { U owner,view,layout; bool operator==(const Scope&b)const{return owner==b.owner&&view==b.view&&layout==b.layout;} };
struct Stamp { U revision=0; bool ready=false; };
class Store {
  Layout l_; Scope s_{}; U grids_=0,bytes_=0;
  std::unique_ptr<Bits[]> data_;
  std::unique_ptr<Stamp[]> stamps_;
 public:
  bool bind(Scope s,U grids,U side,U budget,int fail=0) {
    Layout l; U count, payload, meta;
    if(data_||!s.owner||!s.view||!s.layout||!grids||!l.init(side)||
       !mul(grids,l.band,count)||!mul(count,sizeof(Bits),payload)||
       !mul(grids,sizeof(Stamp),meta)||payload>budget||meta>budget-payload||
       payload>std::numeric_limits<size_t>::max()||meta>std::numeric_limits<size_t>::max()||
       l.area>std::numeric_limits<size_t>::max()/sizeof(Bits)) return false;
    std::unique_ptr<Bits[]> d(fail==1?nullptr:new(std::nothrow) Bits[size_t(count)]);
    if(!d)return false;
    std::unique_ptr<Stamp[]> st(fail==2?nullptr:new(std::nothrow) Stamp[size_t(grids)]);
    if(!st)return false;
    data_=std::move(d);stamps_=std::move(st);l_=l;s_=s;grids_=grids;bytes_=payload+meta;return true;
  }
  U bytes()const{return bytes_;}
  bool invalidate(Scope s,U grid,U revision) {
    if(!data_||!(s==s_)||grid>=grids_||!revision||revision<=stamps_[grid].revision)return false;
    stamps_[grid]={revision,false};return true;
  }
  /* Caller supplies a quiescent complete dense grid and independently valid stamp.
   * Source cannot alias the private backing array. No allocation after bind. */
  bool capture(Scope s,U grid,U revision,const Bits *src,U count) {
    if(!data_||!(s==s_)||grid>=grids_||!src||count!=l_.area||!revision)return false;
    auto &st=stamps_[grid];
    if(revision<st.revision||(revision==st.revision&&st.ready))return false;
    Bits *dst=data_.get()+grid*l_.band;
    U i=0;
    for(U y=0;y<l_.side;++y){
      const Bits *row=src+y*l_.side;
      if(l_.side<=4||y<2||y>=l_.side-2){
        std::memcpy(dst+i,row,size_t(l_.side)*sizeof(Bits));i+=l_.side;
      }else{
        std::memcpy(dst+i,row,2*sizeof(Bits));i+=2;
        std::memcpy(dst+i,row+l_.side-2,2*sizeof(Bits));i+=2;
      }
    }
    st={revision,true};return true;
  }
  bool read(Scope s,U grid,U revision,U x,U y,Bits &out)const{
    U i;
    if(!data_||!(s==s_)||grid>=grids_||!stamps_[grid].ready||
       stamps_[grid].revision!=revision||!l_.index(x,y,i))return false;
    out=data_[grid*l_.band+i];return true;
  }
};
int main(){
  U checked=0;std::mt19937 rng(42);Scope s{1,2,3},other{1,4,3};
  for(U side:{1,2,3,4,5,9,17,33,65,129,257,513}){
    Layout l;ck(l.init(side));std::vector<bool> seen(l.band);U n=0;
    std::vector<Bits> src(l.area);for(auto &b:src)for(auto &v:b)v=rng();
    Store st;ck(st.bind(s,1,side,100000000));ck(st.capture(s,0,1,src.data(),src.size()));
    for(U y=0;y<side;++y)for(U x=0;x<side;++x){U i=0;Bits out{};
      bool border=x<2||y<2||x+2>=side||y+2>=side;
      ck(l.index(x,y,i)==border);ck(st.read(s,0,1,x,y,out)==border);
      if(border){ck(i<l.band&&!seen[i]);seen[i]=true;++n;ck(out==src[y*side+x]);}
      ++checked;
    }
    ck(n==l.band);ck(!st.read(s,0,1,side,0,src[0]));
  }
  std::cout<<"mapping and exact bits PASS; checked="<<checked<<'\n';
  {Store st;std::vector<Bits> src(81,Bits{0x80000000u,0x7fc01234u,0xff800000u});Bits out{};
   ck(st.bind(s,2,9,100000));ck(st.capture(s,0,1,src.data(),81));ck(st.capture(s,1,1,src.data(),81));
   ck(!st.capture(s,0,1,src.data(),81));ck(!st.read(other,0,1,0,0,out));
   ck(st.invalidate(s,0,2));ck(!st.read(s,0,1,0,0,out));ck(!st.capture(s,0,1,src.data(),81));
   ck(!st.capture(s,0,2,src.data(),80));ck(!st.read(s,0,2,0,0,out));
   ck(st.read(s,1,1,0,0,out)&&out==src[0]);ck(st.capture(s,0,2,src.data(),81));ck(st.read(s,0,2,0,0,out)&&out==src[0]);
   ck(!st.invalidate(s,0,2));}
  std::cout<<"scope, revision, invalidation and special bits PASS\n";
  for(int fail:{1,2}){Store st;ck(!st.bind(s,2,9,100000,fail));ck(st.bytes()==0);ck(st.bind(s,2,9,100000));}
  {Store st;ck(!st.bind(s,2,9,1));ck(!st.bind(s,1,~U(0),~U(0)));ck(!st.bind(s,~U(0),9,~U(0)));}
  std::cout<<"budget, overflow and injected allocations PASS\n";
  Layout l;ck(l.init(257));U grids=4624;U payload=grids*l.band*sizeof(Bits),meta=grids*sizeof(Stamp);
  std::cout<<"S300 band samples="<<grids*l.band<<" payload="<<payload<<" metadata="<<meta<<" total="<<payload+meta<<'\n';
}
