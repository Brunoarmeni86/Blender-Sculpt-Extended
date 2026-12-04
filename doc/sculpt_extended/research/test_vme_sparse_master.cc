// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_sparse_master.hh"
#include <cassert>
#include <sstream>
#include <iostream>
using namespace vme;
int main(){
  const auto l=*Layout::make(6144,10,32);
  Binding id{1,2,3,4,5,6,7,10};
  MasterChannel d{MasterKind::displacement,0},layer{MasterKind::layer,11};
  const U64 total=l.count()*3;
  const U64 end_page=(total-1)/7*7;
  std::string bytes;
  auto append=[&](std::uint32_t v){for(unsigned i=0;i<4;++i)bytes.push_back(char((v>>(i*8))&255u));};
  for(unsigned i=0;i<7;++i)append(0x3f800000u+i);
  for(unsigned i=0;i<total-end_page;++i)append(0x40000000u+i);
  for(unsigned i=0;i<3;++i)append(0x80000000u+i);
  std::vector<MasterExtent> e{
    {d,0,7,0,ExtentKind::stored},
    {d,end_page,total-end_page,28,ExtentKind::stored},
    {layer,0,4,0,ExtentKind::zero},
    {layer,4,3,28+4*(total-end_page),ExtentKind::stored},
    {layer,7,total-7,0,ExtentKind::zero}};
  std::istringstream input(bytes,std::ios::binary);
  SparseMasterStream backend(input,l,id,e,16,4096);
  auto never=[](){return false;};
  MasterReader<SparseMasterStream,decltype(never)> reader(l,id,backend,never,7,28,100,700);
  std::array<std::uint32_t,3> out{};
  assert(reader.read_words(d,{0,0,0},out)==Status::ok && out[0]==0x3f800000u);
  const auto saved=out;
  assert(reader.read_words(d,{0,100,0},out)==Status::evaluator_refused && out==saved);
  assert(total>std::numeric_limits<std::uint32_t>::max());
  // Access one fully covered stored page at a very high logical address.
  std::vector<std::uint32_t> last(std::size_t(total-end_page),0);
  assert(backend.read({id,d,end_page,total-end_page},last.data())==PageRead::complete);
  for(U64 i=0;i<last.size();++i)assert(last[i]==0x40000000u+i);
  assert(reader.read_words(layer,{0,1,0},out)==Status::ok);
  assert(out[0]==0 && out[1]==0x80000000u && out[2]==0x80000001u);
  const std::array<std::uint32_t,3> zero{};
  assert(reader.read_words(layer,{6143,512,512},out)==Status::ok && out==zero);
  // Malformed indices fail before any query.
  for(auto invalid:std::vector<std::vector<MasterExtent>>{
    {{d,0,7,0,ExtentKind::stored},{d,6,1,28,ExtentKind::stored}},
    {{d,0,7,0,ExtentKind::stored},{layer,0,3,0,ExtentKind::stored}},
    {{d,0,7,0,ExtentKind::zero}},
    {{layer,total,1,0,ExtentKind::zero}},
    {{d,0,7,2,ExtentKind::stored}}}){
    bool refused=false;
    try{SparseMasterStream bad(input,l,id,invalid,16,4096);}
    catch(Status status){refused=status==Status::invalid;}
    assert(refused);
  }
  bool refused=false;
  try{SparseMasterStream bad(input,l,id,e,16,1);}
  catch(Status status){refused=status==Status::budget;}
  assert(refused);
  input.str(bytes.substr(0,bytes.size()-4));
  std::array<std::uint32_t,7> page{};
  assert(backend.read({id,layer,0,7},page.data())==PageRead::error);
  std::cout<<"VME_SPARSE_MASTER_PASS logical_words="<<total<<" backing_bytes="<<bytes.size()
           <<" extents="<<backend.extents()<<" native=0\n";
}
