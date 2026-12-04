// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_bake_sample.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <random>
using namespace vme;
static Surface value(Sample s){
  return {{float(s.grid)*.001f+float(s.x)*.125f,float(s.y)*.0625f,
           float((s.x*7+s.y*3+s.grid*5)%31)*.003f},
          {float(s.x%7)*.125f,float(s.y%5)*.25f,1.f},float((s.x+s.y+s.grid)%9)*.125f};
}
struct Source {
  Binding id{1,2,3,4,5,6,7,9};
  unsigned calls=0,stale=0,fail=0,nonfinite=0;
  Binding binding()const{return id;}
  bool read(Sample s,Surface &r){
    ++calls;r=value(s);
    if(calls==stale)++id.payload;
    if(calls==nonfinite)r.normal[0]=std::numeric_limits<float>::quiet_NaN();
    return calls!=fail;
  }
};
static std::array<float,7> pack(const Surface &s){
  return {s.position[0],s.position[1],s.position[2],s.normal[0],s.normal[1],s.normal[2],s.mask};
}
// Independent dense array fixture, literal native four-term bilinear expression.
static std::array<float,7> dense(const std::vector<Surface> &data,unsigned side,float u,float v){
  float x=u*float(side-1),y=v*float(side-1);
  unsigned x0=unsigned(x),y0=unsigned(y);
  unsigned x1=std::min(x0+1,side-1),y1=std::min(y0+1,side-1);
  float a=x-float(x0),b=y-float(y0);
  const auto p0=pack(data[y0*side+x0]),p1=pack(data[y0*side+x1]),
             p2=pack(data[y1*side+x1]),p3=pack(data[y1*side+x0]);
  std::array<float,7> out{};
  for(unsigned k=0;k<7;++k)
    out[k]=p0[k]*((1.f-a)*(1.f-b))+p1[k]*(a*(1.f-b))+p2[k]*(a*b)+p3[k]*((1.f-a)*b);
  return out;
}
int main(){
  auto l=*Layout::make(6144,9,32);
  auto never=[](){return false;};
  Source s;
  std::vector<Surface> data;
  for(unsigned y=0;y<l.side();++y)for(unsigned x=0;x<l.side();++x)data.push_back(value({123,x,y}));
  U64 checked_count=0;
  auto check=[&](float u,float v){
    auto r=bake_sample(l,123,u,v,s.id,s,never);
    assert(r.status==Status::ok && r.surface && r.reads<=4);
    auto a=pack(*r.surface),b=dense(data,l.side(),u,v);
    assert(std::memcmp(a.data(),b.data(),sizeof(a))==0);
    ++checked_count;
  };
  for(unsigned y=0;y<=256;++y)for(unsigned x=0;x<=256;++x)
    check(float(x)/256.f,float(y)/256.f);
  std::mt19937 gen(123);
  std::uniform_real_distribution<float> dist(0.f,1.f);
  for(unsigned i=0;i<10000;++i)check(dist(gen),dist(gen));
  for(unsigned i=1;i<8;++i){
    float u=float(i)/8.f;
    check(std::nextafter(u,0.f),.45f);check(u,.45f);check(std::nextafter(u,1.f),.45f);
  }
  auto r=bake_sample(l,123,1.f,1.f,s.id,s,never);
  assert(r.reads==1 && r.status==Status::ok);
  auto seam=bake_stencil(l,123,31.75f/256.f,31.75f/256.f);
  assert(seam);
  auto t0=*l.owner(seam->sample[0]),t2=*l.owner(seam->sample[2]);
  assert(t0.x==0 && t0.y==0 && t2.x==1 && t2.y==1);
  Source fault;fault.stale=4;
  r=bake_sample(l,123,.1f,.2f,fault.id,fault,never);
  assert(r.status==Status::stale && !r.surface);
  Source fail;fail.fail=2;
  r=bake_sample(l,123,.1f,.2f,fail.id,fail,never);
  assert(r.status==Status::evaluator_refused && !r.surface);
  Source nan;nan.nonfinite=1;
  r=bake_sample(l,123,.1f,.2f,nan.id,nan,never);
  assert(r.status==Status::nonfinite && !r.surface);
  Source cancel;
  r=bake_sample(l,123,.1f,.2f,cancel.id,cancel,[&](){return cancel.calls>=2;});
  assert(r.status==Status::cancelled && !r.surface);
  for(float u:{-0.01f,1.01f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}){
    Source bad;r=bake_sample(l,123,u,.5f,bad.id,bad,never);
    assert(r.status==Status::invalid && !r.surface && bad.calls==0);
  }
  r=bake_sample(l,6144,.5f,.5f,s.id,s,never);
  assert(r.status==Status::invalid && !r.surface);
  std::cout<<"VB01_SAMPLE_PASS comparisons="<<checked_count<<" logical_samples="<<l.count()<<" max_reads=4 native=0\n";
}
