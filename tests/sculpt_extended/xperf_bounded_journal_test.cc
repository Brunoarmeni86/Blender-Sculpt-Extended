/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_xperf_journal.hh"
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>
using namespace blender::bke::xperf;
static void ck(bool b) { if (!b) std::abort(); }
int main() {
  Ticket t{1,2,3,8,300000,1000}, next=t; ++next.publication;
  constexpr uint64_t cap=128, budget=400000;
  for(int failure=1;failure<=3;++failure) { Journal j; ck(!j.bind(t,budget,cap,failure)); ck(!j.valid() && j.bytes()==0); ck(j.bind(t,budget,cap)); }
  { Journal j; ck(!j.bind(t,1,cap)); ck(j.bind(t,budget,cap)); ck(j.bytes()==359020); ck(!j.bind(t,budget,cap));
    ck(j.mark_word(t,0,1)); ck(!j.mark_word(next,0,2)); ck(j.word(0)==1);
    ck(!j.retire(next,Boundary::FailedOrPartial)); ck(j.word(0)==1);
    ck(j.retire(next,Boundary::VerifiedFull)); ck(j.word(0)==0 && j.active_pages()==0);
    ck(!j.mark_word(t,0,1)); ck(j.mark_word(next,0,2)); }
  { Ticket small{1,2,3,2,1,10001}; Journal j; ck(j.bind(small,10000,3));
    std::vector<uint64_t> ref(j.word_count()); std::mt19937_64 rng(77);
    for(int k=0;k<10000;++k) { uint64_t i=rng()%ref.size(), m=rng(); if(i==ref.size()-1) m&=(1ULL<<17)-1; ck(j.mark_word(small,i,m)); ref[i]|=m; }
    for(size_t i=0;i<ref.size();++i) ck(j.word(i)==ref[i]);
    ck(!j.mark_word(small,ref.size()-1,1ULL<<17)); ck(!j.valid()); ck(j.word(0)==ref[0]); }
  { Journal a,b; ck(a.bind(t,budget,2)&&b.bind(t,budget,2)); ck(a.mark_word(t,0,1)); ck(b.mark_word(t,64,2)); ck(b.mark_word(t,128,4));
    ck(!a.merge(b)); ck(!a.valid()&&a.word(0)==1&&a.word(64)==0&&a.word(128)==0); ck(a.retire(next,Boundary::VerifiedFull)); ck(a.valid()); ck(!a.merge(b)); }
  { Journal a,b; ck(a.bind(t,budget,3)&&b.bind(t,budget,2)); ck(a.mark_word(t,0,1)); ck(b.mark_word(t,0,2)); ck(b.mark_word(t,64,4)); ck(a.merge(b)); ck(a.word(0)==3&&a.word(64)==4&&a.active_pages()==2); ck(a.merge(a)); ck(a.word(0)==3); }
  { Journal a; ck(a.bind(t,budget,1)); ck(a.mark_word(t,a.word_count()-1,1ULL<<63)); ck(!a.mark_word(t,0,1)); ck(a.active_pages()==1); ck(a.word(a.word_count()-1)==(1ULL<<63)); }
  std::cout << "XP01-B4c: 6 groups PASS\n";
}
