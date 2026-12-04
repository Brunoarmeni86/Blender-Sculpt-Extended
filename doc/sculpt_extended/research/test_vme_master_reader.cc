// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_master_reader.hh"
#include <cassert>
#include <iostream>
using namespace vme;
struct Source {
  Binding id{1,2,3,4,5,6,7,10};
  U64 last=0,calls=0,fail=0,stale=0;
  bool missing=false,zero=false,nonfinite=false;
  Binding binding()const{return id;}
  static std::uint32_t value(U64 offset){
    // Bit pattern deliberately crosses signed zero and NaN representations.
    return std::uint32_t(offset^(offset>>32)^0x80000000u);
  }
  PageRead read(MasterPage r,std::uint32_t *dst){
    assert(r.binding==id && r.count>0);
    ++calls;last=r.first_word;
    if(calls==stale)++id.payload;
    if(missing)return PageRead::missing;
    if(zero)return PageRead::explicit_zero;
    for(U64 i=0;i<r.count;++i)dst[i]=nonfinite?0x7fc01234u:value(r.first_word+i);
    return calls==fail?PageRead::error:PageRead::complete;
  }
};
int main(){
  auto l=*Layout::make(6144,10,32);
  Source s;
  bool cancel=false;
  auto cancelled=[&]{return cancel;};
  MasterChannel disp{MasterKind::displacement,0},layer{MasterKind::layer,17},mask{MasterKind::mask,0};
  using Reader=MasterReader<Source,decltype(cancelled)>;
  Reader reader(l,s.id,s,cancelled,7,28,100,700);
  Sample end{6143,512,512};
  U64 first=*l.index(end)*3;
  assert(first>std::numeric_limits<std::uint32_t>::max());
  std::array<std::uint32_t,3> words{};
  assert(reader.read_words(disp,end,words)==Status::ok);
  for(unsigned i=0;i<3;++i)assert(words[i]==Source::value(first+i));
  assert(reader.resident_bytes()==28 && s.last>std::numeric_limits<std::uint32_t>::max());
  U64 before=s.calls;
  assert(reader.read_words(disp,end,words)==Status::ok && s.calls==before);
  // A sample straddles a page boundary. Failed second page cannot expose
  // partial output, even though its backend wrote partial staging bytes.
  Sample cross{0,2,0}; // word offset 6, 7-word pages
  words={1,2,3};
  const auto sentinel=words;
  s.fail=s.calls+2;
  assert(reader.read_words(disp,cross,words)==Status::evaluator_refused && words==sentinel);
  s.fail=0;
  assert(reader.read_words(disp,cross,words)==Status::ok);
  for(unsigned i=0;i<3;++i)assert(words[i]==Source::value(6+i));
  s.missing=true;words=sentinel;
  assert(reader.read_words(layer,cross,words)==Status::evaluator_refused && words==sentinel);
  s.missing=false;s.zero=true;
  const std::array<std::uint32_t,3> zeros{};
  assert(reader.read_words(layer,cross,words)==Status::ok && words==zeros);
  assert(reader.read_words(mask,cross,words)==Status::invalid);
  s.zero=false;s.nonfinite=true;
  std::array<float,3> f{1,2,3};
  const auto old=f;
  assert(reader.read_finite(disp,{0,20,0},f)==Status::nonfinite && f==old);
  assert(reader.read_words(disp,{0,20,0},words)==Status::ok && words[0]==0x7fc01234u);
  cancel=true;
  assert(reader.read_words(disp,{0,20,0},words)==Status::cancelled);
  cancel=false;
  s.stale=s.calls+1;words=sentinel;
  assert(reader.read_words(disp,{0,100,0},words)==Status::stale && words==sentinel);
  assert(reader.read_words(disp,{0,20,0},words)==Status::stale);
  Source t;
  Reader limited(l,t.id,t,cancelled,7,28,1,7);
  assert(limited.read_words(disp,cross,words)==Status::budget);
  assert(limited.stats().loads==1 && limited.resident_bytes()==28);
  bool rejected=false;
  try{Reader too_big(l,t.id,t,cancelled,7,27,1,7);}
  catch(Status v){rejected=v==Status::budget;}
  assert(rejected);
  std::cout<<"VME_MASTER_READER_PASS L10_samples="<<l.count()<<" end_word="<<first
           <<" resident_bytes="<<reader.resident_bytes()<<" native=0\n";
}
