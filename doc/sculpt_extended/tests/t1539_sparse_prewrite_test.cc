/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_sparse_prewrite.hh"
#include "BKE_multires_journal_coverage.hh"
#include <cstdio>
#include <cstdlib>

using namespace blender::bke::multires_journal;
using P = PrewritePosition;
static void check(bool b) { if (!b) std::abort(); }
static constexpr Scope scope{1,2,3,7,3,2};

struct Fixture {
  P live[3][2] = {{{1,2,3},{4,5,6}},{{7,8,9},{10,11,12}},{{13,14,15},{16,17,18}}};
  P reference[3][2];
  SparsePrewrite sparse;
  explicit Fixture(uint64_t budget = SparsePrewrite::default_budget)
  {
    std::memcpy(reference,live,sizeof(live));
    check(sparse.arm_clean(scope,budget));
  }
  PrewriteResult capture(int grid)
  {
    return sparse.capture_before(scope,grid,live[grid],2);
  }
  PrewriteDelta delta()
  {
    return sparse.compare_captured(scope,[&](int g){return live[g];},[](int,int){});
  }
  bool net_parity()
  {
    for (uint64_t j=0;j<sparse.captured_count();++j) {
      const int g=sparse.captured_grid(j);
      if (std::memcmp(reference[g],sparse.original(g),sizeof(reference[g]))!=0) return false;
    }
    const auto full=compare_coverage(scope,scope,6,6,
      [&](uint64_t i)->const P&{return reference[i/2][i%2];},
      [&](uint64_t i)->const P&{return live[i/2][i%2];},
      [](int){return true;},[](int){return true;},[](uint64_t){return true;},true);
    const auto d=delta();
    return d.valid && full.nonfinite==0 && d.changed_samples==full.changed_samples &&
           d.changed_grids==full.changed_grids;
  }
};

int main()
{
  {
    Fixture f;
    check(f.sparse.payload_bytes()==0 && f.sparse.captured_count()==0);
    check(f.delta().valid && f.net_parity());
  }
  {
    Fixture f;
    check(f.capture(1)==PrewriteResult::Captured);
    f.live[1][0][0]=42;
    check(f.capture(1)==PrewriteResult::AlreadyCaptured);
    f.live[1][1][2]=99;
    check(f.sparse.original(1)[0][0]==7 && f.sparse.payload_bytes()==24);
    check(f.delta().changed_samples==2 && f.net_parity());
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.live[0][0][0]+=1;
    f.live[0][0][0]-=1;
    check(f.delta().changed_samples==0 && f.net_parity());
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.live[0][0][0]=0.0f;
    check(f.net_parity());
    /* Next window verifies exact signed zero, not float equality. */
    f.sparse.retire_after_verified_boundary();
    Scope next=scope; ++next.publication;
    check(f.sparse.arm_clean(next));
    check(f.sparse.capture_before(next,0,f.live[0],2)==PrewriteResult::Captured);
    f.live[0][0][0]=-0.0f;
    const auto d=f.sparse.compare_captured(next,[&](int g){return f.live[g];},[](int,int){});
    check(d.valid && d.changed_samples==1);
  }
  {
    Fixture f(24);
    check(f.capture(0)==PrewriteResult::Captured);
    f.live[0][0][0]=42;
    check(f.capture(1)==PrewriteResult::Refused);
    check(f.sparse.state()==PrewriteState::Invalid && f.sparse.failure()==PrewriteFailure::Budget);
    check(f.sparse.original(0)[0][0]==1 && !f.delta().valid);
    check(f.capture(0)==PrewriteResult::Refused);
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.sparse.unknown_before_write();
    f.live[1][0][0]=123;
    check(f.sparse.failure()==PrewriteFailure::UnknownWriter && !f.delta().valid);
    check(f.sparse.original(0)[0][0]==1);
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.live[0][0][0]=42;
    /* Missing hook on another grid: sparse reports only its own net set. */
    f.live[2][0][0]=123;
    check(f.delta().valid && !f.net_parity());
  }
  {
    Fixture f;
    /* A late capture after an untracked same-grid write cannot recover history. */
    f.live[1][0][0]=42;
    check(f.capture(1)==PrewriteResult::Captured);
    f.live[1][1][0]=43;
    check(!f.net_parity());
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.live[0][0][0]=std::numeric_limits<float>::infinity();
    check(!f.delta().valid && f.sparse.failure()==PrewriteFailure::Nonfinite);
  }
  {
    Fixture f;
    f.live[2][0][0]=std::numeric_limits<float>::quiet_NaN();
    check(f.capture(2)==PrewriteResult::Refused);
    check(f.sparse.failure()==PrewriteFailure::Nonfinite);
  }
  {
    Fixture f;
    Scope stale=scope; ++stale.view;
    check(f.sparse.capture_before(stale,0,f.live[0],2)==PrewriteResult::Refused);
    check(f.sparse.failure()==PrewriteFailure::Scope);
  }
  {
    Fixture f;
    check(f.sparse.capture_before(scope,0,f.live[0],1)==PrewriteResult::Refused);
    check(f.sparse.failure()==PrewriteFailure::Layout);
  }
  {
    Fixture f;
    check(f.capture(0)==PrewriteResult::Captured);
    f.sparse.retire_after_verified_boundary();
    check(f.sparse.payload_bytes()==0 && f.sparse.original(0)==nullptr);
    check(!f.sparse.arm_clean(scope)); /* reused window forbidden */
    check(f.sparse.failure()==PrewriteFailure::Scope);
  }
  {
    check(layer_local_route(true,false,false)==LayerLocalRoute::Full);
    check(layer_local_route(false,true,true)==LayerLocalRoute::Full);
    check(layer_local_route(true,false,true)==LayerLocalRoute::LegacyControl);
    check(layer_local_route(true,true,false)==LayerLocalRoute::Verified);
  }
  {
    Fixture f;
    f.live[0][0][0]=42;
    f.live[2][1][0]=99;
    /* Old grid journal is a strict subset of PBVH candidates: the old
     * inclusion check succeeds while the independent scan catches grid 2. */
    const auto full=compare_coverage(scope,scope,6,6,
        [&](uint64_t i)->const P&{return f.reference[i/2][i%2];},
        [&](uint64_t i)->const P&{return f.live[i/2][i%2];},
        [](int g){return g==0;},[](int){return true;},[](uint64_t i){return i==0;},true);
    check(full.status==CompareStatus::Mismatch && full.missing_grids==1 &&
          full.missing_samples==1 && full.journal_outside_pbvh==0);
    check(layer_local_route(true,false,false)==LayerLocalRoute::Full);
  }
  {
    Fixture f;
    f.live[0][0][0]=42;
    f.live[0][1][0]=99;
    /* Both grid journals agree, but a second writer in the same grid
     * changes an omitted sample. */
    const auto full=compare_coverage(scope,scope,6,6,
        [&](uint64_t i)->const P&{return f.reference[i/2][i%2];},
        [&](uint64_t i)->const P&{return f.live[i/2][i%2];},
        [](int g){return g==0;},[](int g){return g==0;},[](uint64_t i){return i==0;},true);
    check(full.status==CompareStatus::Mismatch && full.missing_grids==0 &&
          full.missing_samples==1);
    check(layer_local_route(true,false,false)==LayerLocalRoute::Full);
  }
  {
    /* Logical layout much larger than old dense metadata budget. Only
     * touched blocks allocate, even when grid IDs are far apart. */
    constexpr Scope huge{1,2,3,7,1000000000,2};
    SparsePrewrite storage;
    check(storage.arm_clean(huge));
    check(storage.metadata_bytes()==0);
    P grid[2]={{{1,2,3}},{{4,5,6}}};
    for (int id : {999999999,0,65,64,1}) {
      check(storage.capture_before(huge,id,grid,2)==PrewriteResult::Captured);
      check(storage.original(id)[0][0]==1);
    }
    check(storage.captured_count()==5 && storage.captured_grid(0)==999999999);
    check(storage.captured_grid(3)==64 && storage.original(63)==nullptr);
    check(storage.capture_before(huge,65,grid,2)==PrewriteResult::AlreadyCaptured);
    check(storage.metadata_bytes()<4096 && storage.payload_bytes()==120);
    const auto d=storage.compare_captured(huge,[&](int){return grid;},[](int,int){});
    check(d.valid && d.changed_samples==0);
    storage.retire_after_verified_boundary();
    check(storage.metadata_bytes()==0 && storage.payload_bytes()==0);
  }
  std::puts("T1539_SPARSE_PREWRITE_PASS lazy_metadata=1");
}
