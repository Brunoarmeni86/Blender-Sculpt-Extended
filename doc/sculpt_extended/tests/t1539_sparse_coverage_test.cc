/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_sparse_coverage.hh"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <array>
using namespace blender::bke::multires_journal;
using P=PrewritePosition;
static constexpr Scope scope{1,2,3,7,4,3};
static void check(bool b) { if(!b) std::abort(); }
struct Fixture {
  P before[4][3]{},live[4][3]{};
  bool journal[4]{},pbvh[4]{},samples[12]{};
  SparsePrewrite storage;
  Fixture(){check(storage.arm_clean(scope));}
  void capture(int g){check(storage.capture_before(scope,g,live[g],3)==PrewriteResult::Captured);}
  void edit(int g,int k,float value){live[g][k][0]=value;journal[g]=pbvh[g]=samples[g*3+k]=true;}
  SparseCoverageCandidate sparse(bool sample_available=true){
    return compare_sparse_candidate(storage,scope,12,[&](int g){return live[g];},
        [&](int g){return journal[g];},[&](int g){return pbvh[g];},
        [&](uint64_t i){return samples[i];},sample_available);
  }
  CoverageResult full(bool sample_available=true){
    return compare_coverage(scope,scope,12,12,[&](uint64_t i)->const P&{return before[i/3][i%3];},
        [&](uint64_t i)->const P&{return live[i/3][i%3];},
        [&](int g){return journal[g];},[&](int g){return pbvh[g];},
        [&](uint64_t i){return samples[i];},sample_available);
  }
  SparseCoverageCandidate indexed(bool sample_available=true){
    std::vector<int> ids;
    for(int g=3;g>=0;--g) if(journal[g]) ids.push_back(g);
    return compare_sparse_candidate_indexed(storage,scope,12,[&](int g){return live[g];},
        ids,[&](int g){return pbvh[g];},[&](uint64_t i){return samples[i];},sample_available);
  }
  void parity(bool sample_available=true){
    const auto reference=full(sample_available);
    check(sparse_candidate_matches(sparse(sample_available),reference));
    check(sparse_candidate_matches(indexed(sample_available),reference));
  }
};
int main(){
  {Fixture f;f.parity();}
  {Fixture f;f.capture(3);f.capture(0);f.edit(3,2,0.001f);f.edit(0,0,123.f);f.parity();}
  {Fixture f;f.capture(1);f.edit(1,1,-0.0f);f.parity();check(f.sparse().assumed.changed_samples==1);}
  {Fixture f;f.capture(0);f.edit(0,0,1);f.edit(0,0,0);f.parity();check(f.sparse().assumed.extra_grids==1);}
  {Fixture f;f.capture(1);f.edit(1,1,1);f.journal[1]=false;f.samples[4]=false;f.pbvh[1]=false;f.parity();check(f.sparse().assumed.missing_grids==1&&f.sparse().assumed.missing_pbvh==1&&f.sparse().assumed.missing_samples==1);}
  {Fixture f;f.journal[2]=true;f.parity();check(f.sparse().assumed.journal_outside_pbvh==1);}
  {Fixture f;f.capture(0);f.edit(0,2,1);f.samples[2]=false;f.parity(false);check(!f.sparse(false).assumed.sample_checked);}
  {Fixture f;f.capture(0);f.edit(0,0,1);f.edit(3,2,2);check(!sparse_candidate_matches(f.sparse(),f.full()));}
  {Fixture f;f.capture(0);f.live[0][0][0]=std::numeric_limits<float>::infinity();check(!f.sparse().valid);}
  {Fixture f;f.storage.unknown_before_write();check(!f.sparse().valid);}
  {Fixture f;auto r=compare_sparse_candidate(f.storage,scope,11,[&](int g){return f.live[g];},[](int){return true;},[](int){return true;},[](uint64_t){return true;},true);check(!r.valid&&r.assumed.reason==CompareReason::Layout);}
  {
    /* L8 layout, only one grid allocated. No full-size allocation or read.
     * This deliberately models a completely covered synthetic write domain,
     * not a live CCG or native permission. */
    constexpr Scope high{1,2,4,8,6144,129*129};
    SparsePrewrite storage;
    check(storage.arm_clean(high));
    auto grid=std::make_unique<P[]>(high.area);
    check(storage.capture_before(high,123,grid.get(),high.area)==PrewriteResult::Captured);
    grid[42][0]=1;
    int reads=0;
    auto r=compare_sparse_candidate(storage,high,uint64_t(high.grids)*high.area,
        [&](int g){check(g==123);++reads;return grid.get();},
        [](int g){return g==123;},[](int g){return g==123;},
        [](uint64_t i){return i==uint64_t(123)*high.area+42;},true);
    check(!baseline_fits(high,uint64_t(high.grids)*high.area,12));
    check(r.valid&&r.assumed.changed_samples==1&&reads==1);
    check(storage.payload_bytes()==uint64_t(high.area)*12);
  }
  {
    constexpr Scope huge{1,2,3,7,1000000000,2};
    SparsePrewrite storage;
    check(storage.arm_clean(huge));
    P a[2]{},b[2]{};
    check(storage.capture_before(huge,999999999,a,2)==PrewriteResult::Captured);
    check(storage.capture_before(huge,7,b,2)==PrewriteResult::Captured);
    a[1][2]=4;
    int reads=0, probes=0;
    auto run=[&](const std::vector<int> &ids){
      return compare_sparse_candidate_indexed(storage,huge,2000000000ULL,
          [&](int g){++reads;check(g==7||g==999999999);return g==7?b:a;},
          ids,[&](int g){++probes;return g!=42;},[](uint64_t){return true;},true);
    };
    auto r=run({999999999,42});
    check(r.valid&&r.visited_grids==3&&reads==2&&probes==3);
    check(r.assumed.changed_samples==1&&r.assumed.changed_grids==1&&
          r.assumed.extra_grids==1&&r.assumed.journal_outside_pbvh==1);
    check(!run({42,42}).valid && !run({-1}).valid && !run({1000000000}).valid);
    r=run({});
    check(r.valid&&r.assumed.missing_grids==1);
  }
  {
    Fixture f; f.capture(0); f.edit(0,0,1); f.edit(3,2,2);
    check(!sparse_candidate_matches(f.indexed(),f.full()));
  }
  std::puts("T1539_SPARSE_COVERAGE_PASS indexed_union=1");
}
