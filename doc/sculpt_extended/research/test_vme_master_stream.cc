// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_master_stream.hh"
#include <cassert>
#include <sstream>
#include <iostream>
using namespace vme;
static void append(std::string &s,std::uint32_t v){
  for(unsigned i=0;i<4;++i)s.push_back(char((v>>(i*8))&255u));
}
int main(){
  auto l=*Layout::make(4,3,2);
  Binding id{1,2,3,4,5,6,7,3};
  MasterChannel d{MasterKind::displacement,0},m{MasterKind::mask,0},layer{MasterKind::layer,12};
  U64 dw=l.count()*3,mw=l.count();
  std::string bytes;
  // A nonzero aligned prefix tests manifest offset arithmetic.
  append(bytes,0xdeadbeefu);
  for(U64 i=0;i<dw;++i)append(bytes,std::uint32_t(i)^0x80000000u);
  for(U64 i=0;i<mw;++i)append(bytes,0x3f000000u);
  std::istringstream input(bytes,std::ios::binary);
  std::vector<MasterRange> ranges{{m,4+dw*4,mw},{d,4,dw}};
  MasterStream stream(input,l,id,ranges,2);
  auto never=[](){return false;};
  MasterReader<MasterStream,decltype(never)> reader(l,id,stream,never,7,28,1000,7000);
  std::array<std::uint32_t,3> words{};
  for(U64 i=0;i<l.count();++i){
    auto s=*l.sample(i);
    assert(reader.read_words(d,s,words)==Status::ok);
    for(unsigned k=0;k<3;++k)assert(words[k]==(std::uint32_t(i*3+k)^0x80000000u));
  }
  std::array<float,3> f{};
  assert(reader.read_finite(m,{3,4,4},f)==Status::ok && f[0]==.5f);
  assert(reader.read_words(layer,{0,0,0},words)==Status::evaluator_refused);
  assert(reader.resident_bytes()==28);
  std::array<std::uint32_t,3> out{1,2,3};
  const auto old=out;
  assert(stream.read({id,d,dw,1},out.data())==PageRead::error && out==old);
  // Truncation after construction must refuse, never fill with zero.
  input.str(bytes.substr(0,bytes.size()-4));
  assert(reader.read_words(m,{3,4,4},out)==Status::evaluator_refused && out==old);
  for(auto invalid:std::vector<std::vector<MasterRange>>{
      {{d,4,dw},{m,8,mw}},{{d,4,dw},{d,4+dw*4,dw}},
      {{d,5,dw}},{{d,4,dw-1}},{{d,std::numeric_limits<U64>::max()-3,dw}}}){
    std::istringstream bad(bytes,std::ios::binary);
    bool rejected=false;
    try{MasterStream x(bad,l,id,invalid,8);}
    catch(Status s){rejected=s==Status::invalid;}
    assert(rejected);
  }
  std::cout<<"VME_MASTER_STREAM_PASS exact_words="<<dw<<" resident_bytes="<<reader.resident_bytes()<<" native=0\n";
}
