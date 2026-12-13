/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "extreme_position_read.hh"
#include <bit>
#include <cstdlib>
#include <iostream>
#include <random>
using namespace blender::bke::extreme_research;
void check(bool b) { if (!b) std::abort(); }
bool bits(Position a, Position b) {
  for (int k=0;k<3;k++) if (std::bit_cast<uint32_t>(a[k]) != std::bit_cast<uint32_t>(b[k])) return false;
  return true;
}
int main() {
  constexpr Slot N=4096;
  std::mt19937 gen(20261213);
  Layout layout{1,2,3,4,5,N};
  Revision rev{layout,1,1,1,1};
  std::vector<Position> raw(N), dense(N);
  std::array<std::vector<Group>,6> stages;
  std::array<std::vector<int>,6> ids;
  for (int stage=0;stage<6;stage++) {
    ids[stage].assign(N,-1);
    // Disjoint ordered groups, with dependencies that cross previous groups.
    for (Slot start=stage%3;start+4<N;start+=5) {
      Group g{stage%2?Kind::Accumulate:Kind::Pair,{start,start+1}};
      if(stage%2)g.slots.push_back(start+2);
      if(stage%3==1)std::reverse(g.slots.begin(),g.slots.end());
      for (Slot s:g.slots)ids[stage][s]=int(stages[stage].size());
      stages[stage].push_back(g);
    }
  }
  auto lookup=[&](int stage,Slot s,Group &g) {
    int i=ids[stage][s]; if(i>=0)g=stages[stage][i];return true;
  };
  auto current=[&](){return rev;};
  auto reference=[&](){
    dense=raw;
    for(const auto &stage:stages)for(const auto &g:stage){
      Position p{};
      for(int k=0;k<3;k++){
        if(g.kind==Kind::Pair)p[k]=(dense[g.slots[0]][k]+dense[g.slots[1]][k])*0.5f;
        else {float sum=0;for(auto s:g.slots)sum+=dense[s][k];p[k]=sum*(1.0f/float(g.slots.size()));}
      }
      for(auto s:g.slots)dense[s]=p;
    }
  };
  size_t max_raw=0, total_queries=0;
  for(int n=0;n<1000;n++){
    std::vector<Slot> targets;
    while(targets.size()<8){Slot s=gen()%N;if(std::find(targets.begin(),targets.end(),s)==targets.end())targets.push_back(s);}
    std::sort(targets.begin(),targets.end());
    auto region=PositionRegion::prepare(layout,targets,256,lookup);check(bool(region));
    max_raw=std::max(max_raw,region->raw_count());Result out;
    for(int repeat=0;repeat<2;repeat++){
      ++rev.geometry;
      for(auto &p:raw)for(auto &x:p)x=float(int(gen()%20001)-10000)*0.00037f;
      reference();size_t queries=0;
      auto read=[&](Slot s,Position &p){p=raw[s];++queries;return true;};
      check(region->read(rev,65536,current,read,out));check(queries==region->raw_count());total_queries+=queries;
      check(out.revision==rev&&out.positions.size()==targets.size());
      for(size_t i=0;i<targets.size();i++)check(bits(out.positions[i],dense[targets[i]]));
      auto saved=out;auto old=rev;--old.geometry;
      check(!region->read(old,65536,current,read,out));
      check(!region->read(rev,1,current,read,out));
      check(!region->read(rev,65536,current,[](Slot,Position &){return false;},out));
      check(!region->read(rev,65536,current,[&](Slot s,Position &p){p=raw[s];p[0]=std::numeric_limits<float>::infinity();return true;},out));
      check(out.revision==saved.revision&&out.positions==saved.positions);
      Revision requested=rev;
      check(!region->read(requested,65536,current,[&](Slot s,Position &p){p=raw[s];++rev.evaluator;return true;},out));
      check(out.revision==saved.revision&&out.positions==saved.positions);
    }
  }
  check(!PositionRegion::prepare(layout,{1,1},10,lookup));
  check(!PositionRegion::prepare(layout,{N},10,lookup));
  check(!PositionRegion::prepare(layout,{1,2},1,lookup));
  auto huge=layout;huge.extent=(1ull<<53)+10;
  auto identity=[](int,Slot,Group &){return true;};
  auto p=PositionRegion::prepare(huge,{huge.extent-1},1,identity);check(bool(p));
  Revision hr{huge,1,1,1,1};Result o;
  check(p->read(hr,1024,[&](){return hr;},[&](Slot s,Position &v){check(s==huge.extent-1);v={1,2,3};return true;},o));
  std::cout<<"PASS 2000 regional reconstructions; max raw="<<max_raw<<" / "<<N<<"; total raw queries="<<total_queries<<"\n";
}
