// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_raw_query.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <utility>
using namespace vme;
static bool same(float a,float b) { return std::memcmp(&a,&b,sizeof(float))==0; }
static void layout_tests()
{
  for (auto level:{1u,4u,5u}) {
    auto l=*Layout::make(3,level,3);
    std::vector<unsigned> hits(static_cast<std::size_t>(l.count()));
    for (U64 g=0;g<l.grids();++g)
      for (unsigned y=0;y<l.axis();++y)
        for (unsigned x=0;x<l.axis();++x) {
          Tile t{g,x,y};
          auto r=*l.rect(t,true);
          for(unsigned sy=r.y0;sy<=r.y1;++sy)
            for(unsigned sx=r.x0;sx<=r.x1;++sx) {
              Sample s{g,sx,sy};
              auto i=*l.index(s);
              auto round=*l.sample(i);
              auto owner=*l.owner(s);
              assert(round.grid==g && round.x==sx && round.y==sy);
              assert(owner.grid==g && owner.x==x && owner.y==y);
              assert(l.byte_offset(s,12)==i*12);
              ++hits[static_cast<std::size_t>(i)];
            }
        }
    for (auto n:hits) assert(n==1);
  }
  auto l=*Layout::make(6144,9,32);
  assert(l.count()==405805056 && l.axis()==8);
  assert(*l.byte_offset(*l.sample(l.count()-1),12)==(l.count()-1)*12);
  auto l11=*Layout::make(6144,11,32);
  assert(l11.count()==6455040000ULL);
  assert(!l11.sample(l11.count()));
  assert(!Layout::make(std::numeric_limits<U64>::max(),13,32));
  assert(!Layout::make(1,0,32));
  assert(!Layout::make(1,9,0));
  assert(!l.index({6144,0,0}));
  assert(!l.rect({0,8,0}));
  assert(!l.byte_offset({0,0,0},std::numeric_limits<U64>::max()));
}
static void ptex_tests()
{
  auto map=*FaceMap::make({4,3,5,4});
  auto l=*Layout::make(16,7,32);
  assert(map.patches()==10);
  unsigned starts[]={0,4,7,12},counts[]={4,3,5,4},patches[]={0,1,4,9};
  // Independent native scalar formula, including exact float bits.
  for(unsigned f=0;f<4;++f)
    for(unsigned c=0;c<counts[f];++c)
      for(unsigned y=0;y<l.side();++y)
        for(unsigned x=0;x<l.side();++x) {
          float gu=float(x)*(1.f/float(l.cells()));
          float gv=float(y)*(1.f/float(l.cells()));
          float u=0,v=0;
          U64 patch=patches[f];
          if (counts[f]!=4) {patch+=c;u=1.f-gv;v=1.f-gu;}
          else {
            switch(c) {
              case 0:u=.5f-gv*.5f;v=.5f-gu*.5f;break;
              case 1:u=.5f+gu*.5f;v=.5f-gv*.5f;break;
              case 2:u=.5f+gv*.5f;v=.5f+gu*.5f;break;
              case 3:u=.5f-gu*.5f;v=.5f+gv*.5f;break;
            }
          }
          auto p=*map.ptex(l,{starts[f]+c,x,y});
          assert(p.patch==patch && same(u,p.uf()) && same(v,p.vf()));
        }
  assert(!FaceMap::make({4,2}));
  assert(!map.ptex(*Layout::make(17,7,32),{0,0,0}));
}
struct Source {
  Binding id{1,2,3,4,5,6,7,9};
  U64 calls=0, fail=0, stale=0, nan=0, alloc=0;
  Binding binding() const {return id;}
  bool evaluate(Sample s,Ptex p,Raw &r) {
    ++calls;
    if (calls==alloc) throw std::bad_alloc();
    if (calls==fail) return false;
    r={{p.uf(),p.vf(),float(s.grid)},-0.f};
    if (calls==nan) r.mask=std::numeric_limits<float>::quiet_NaN();
    if (calls==stale) ++id.payload;
    return true;
  }
};
static void query_tests()
{
  auto l=*Layout::make(6144,9,32);
  auto m=*FaceMap::make(std::vector<unsigned>(1536,4));
  Tile tile{1000,3,4};
  Budget b{1089,1089*sizeof(Raw)};
  auto no=[](){return false;};
  Source s;
  auto result=query_raw_tile(l,m,tile,s.id,b,s,no);
  assert(result.status==Status::ok && result.calls==1089 && result.values.size()==1089);
  assert(s.calls==1089 && same(result.values[0].mask,-0.f));
  assert(same(result.values[0].position[0],.25f));
  assert(same(result.values[0].position[1],.3125f));
  Source limited;
  auto r=query_raw_tile(l,m,tile,limited.id,{1088,b.max_output_bytes},limited,no);
  assert(r.status==Status::budget && r.values.empty() && limited.calls==0);
  r=query_raw_tile(l,m,tile,limited.id,{1089,b.max_output_bytes-1},limited,no);
  assert(r.status==Status::budget && r.values.empty() && limited.calls==0);
  Source wrong;
  auto expected=wrong.id;++expected.storage;
  r=query_raw_tile(l,m,tile,expected,b,wrong,no);
  assert(r.status==Status::stale && r.values.empty() && wrong.calls==0);
  for(unsigned k=0;k<4;++k) {
    Source fault;
    if(k==0)fault.fail=17;
    if(k==1)fault.stale=1089; // final validation, after final callback
    if(k==2)fault.nan=9;
    if(k==3)fault.alloc=3;
    r=query_raw_tile(l,m,tile,fault.id,b,fault,no);
    Status statuses[]={Status::evaluator_refused,Status::stale,Status::nonfinite,Status::allocation_failed};
    assert(r.status==statuses[k] && r.values.empty() && r.calls==fault.calls);
  }
  Source cancel;
  r=query_raw_tile(l,m,tile,cancel.id,b,cancel,[&](){return cancel.calls>=10;});
  assert(r.status==Status::cancelled && r.calls==10 && r.values.empty());
  Source invalid;
  r=query_raw_tile(l,m,{0,8,0},invalid.id,b,invalid,no);
  assert(r.status==Status::invalid && r.values.empty() && invalid.calls==0);
  std::cout<<"VME_RAW_L9_LOGICAL samples="<<l.count()<<" evaluated="<<result.calls
           <<" payload_bytes="<<result.values.size()*sizeof(Raw)<<" native=0\n";
}
int main()
{
  layout_tests();ptex_tests();query_tests();
  std::cout<<"VME_RAW_QUERY_PASS\n";
}
