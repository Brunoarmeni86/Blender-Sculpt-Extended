// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_master_reader.hh"
#include <cassert>
#include <iostream>
using namespace vme;
struct Source {
  Binding id{1,2,3,4,5,6,7,9};
  U64 calls=0;
  bool fail=false;
  Binding binding()const{return id;}
  PageRead read(const MasterPage &p,std::uint32_t *dst){
    ++calls;
    for(U64 i=0;i<p.count;++i)dst[i]=std::uint32_t(p.first_word+i)^std::uint32_t(p.channel.layer_id);
    return fail?PageRead::error:PageRead::complete;
  }
};
int main(){
  auto l=*Layout::make(6144,9,32);
  Source s;
  bool cancel=false;
  auto cancelled=[&]{return cancel;};
  MasterChannel disp{MasterKind::displacement,0},layer{MasterKind::layer,11},mask{MasterKind::mask,0};
  using Reader=MasterReader<Source,decltype(cancelled)>;
  Reader cache(l,s.id,s,cancelled,12,144,1000,12000,3);
  assert(cache.slots()==3 && cache.resident_bytes()==144);
  std::array<std::uint32_t,3> out{};
  for(int i=0;i<100;++i){
    assert(cache.read_words(disp,{0,0,0},out)==Status::ok && out[0]==0);
    assert(cache.read_words(layer,{0,0,0},out)==Status::ok && out[0]==11);
    assert(cache.read_words(mask,{0,0,0},out)==Status::ok && out[0]==0);
  }
  assert(s.calls==3);
  Source baseline;
  Reader one(l,baseline.id,baseline,cancelled,12,48,1000,12000);
  for(int i=0;i<100;++i){
    assert(one.read_words(disp,{0,0,0},out)==Status::ok);
    assert(one.read_words(layer,{0,0,0},out)==Status::ok);
    assert(one.read_words(mask,{0,0,0},out)==Status::ok);
  }
  assert(baseline.calls==300);
  // Touch displacement, then a different page. Layer is LRU.
  assert(cache.read_words(disp,{0,0,0},out)==Status::ok);
  assert(cache.read_words(disp,{0,20,0},out)==Status::ok && s.calls==4);
  assert(cache.read_words(mask,{0,0,0},out)==Status::ok && s.calls==4);
  assert(cache.read_words(layer,{0,0,0},out)==Status::ok && s.calls==5);
  s.fail=true;
  const auto saved=out;
  assert(cache.read_words(disp,{0,40,0},out)==Status::evaluator_refused && out==saved);
  U64 calls=s.calls;
  assert(cache.read_words(layer,{0,0,0},out)==Status::ok && s.calls==calls);
  s.fail=false;
  assert(cache.read_words(disp,{0,40,0},out)==Status::ok);
  cancel=true;
  assert(cache.read_words(disp,{0,40,0},out)==Status::cancelled);
  cancel=false;
  calls=s.calls;
  assert(cache.read_words(disp,{0,40,0},out)==Status::ok && s.calls==calls+1);
  ++s.id.payload;
  assert(cache.read_words(disp,{0,40,0},out)==Status::stale);
  bool rejected=false;
  try{Reader bad(l,s.id,s,cancelled,12,143,1000,12000,3);}
  catch(Status v){rejected=v==Status::budget;}
  assert(rejected);
  std::cout<<"VME_MASTER_CACHE_PASS alternating_channel_reads=300 one_slot_loads=300 three_slot_loads=3 native=0\n";
}
