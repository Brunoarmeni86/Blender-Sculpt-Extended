/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_region_transaction.hh"
#include "BKE_multires_publication_recovery.hh"
#include "BKE_multires_mutation_batch.hh"
#include <cstdio>
#include <cstdlib>

using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }

struct Fixture {
  GridTriple grids[3][2] = {{{1,2,3},{4,5,6}},{{7,8,9},{10,11,12}},{{13,14,15},{16,17,18}}};
  GridTriple original[3][2];
  GridTriple replacement[2]{};
  const int selected[2]={2,0};
  int binding=1, revision=3, publishes=0, restores=0;
  bool replaced=false;
  RegionTransaction tx;
  Fixture() {
    std::memcpy(original,grids,sizeof(grids));
    check(tx.prepare(3,1,2,selected,2,4,
          [&](int g){return GridPayloadView{grids[g],1,2};},
          [](uint64_t i,int a){return float(100+i*3+a);}));
  }
  GridTriple *destination(int g) { return replaced && g==0 ? replacement : grids[g]; }
  bool install(bool result) {
    ++publishes;
    check(grids[2][0][0]==100 && grids[0][0][0]==106);
    binding=2; ++revision;
    return result;
  }
  bool restore(bool result) {
    ++restores;
    check(std::memcmp(original,grids,sizeof(grids))==0);
    binding=1; ++revision;
    return result;
  }
  template<typename Publish,typename Restore>
  RegionCommitResult commit(const Publish &p,const Restore &r,bool inject=false) {
    return tx.commit_with_publication([&](int g){return destination(g);},p,r,inject);
  }
  bool unchanged() { return std::memcmp(original,grids,sizeof(grids))==0; }
};

int main()
{
  {
    Fixture f;
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Committed);
    check(f.binding==2 && f.publishes==1 && f.restores==0 && f.revision==4);
    check(std::memcmp(f.original[1],f.grids[1],sizeof(f.grids[1]))==0);
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},[&]{return f.restore(true);})==
          RegionCommitResult::RolledBack);
    check(f.unchanged() && f.binding==1 && f.revision==5);
    check(f.publishes==1 && f.restores==1);
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Refused);
  }
  {
    Fixture f;
    check(f.commit([&]{++f.publishes;return false;},[&]{return f.restore(true);})==
          RegionCommitResult::RolledBack);
    check(f.unchanged() && f.binding==1 && f.restores==1);
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},[&]{return f.restore(false);})==
          RegionCommitResult::Fatal);
    check(f.unchanged());
  }
  {
    Fixture f;
    check(f.commit([&]{f.install(true);f.grids[0][0][0]=42;return true;},
                   [&]{return f.restore(true);})==RegionCommitResult::RolledBack);
    check(f.unchanged() && f.binding==1);
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);},true)==
          RegionCommitResult::RolledBack);
    check(f.unchanged() && f.publishes==0 && f.restores==0);
  }
  {
    Fixture f;
    f.replaced=true;
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Refused);
    check(f.unchanged() && f.publishes==0 && f.restores==0);
  }
  {
    Fixture f;
    check(f.commit([&]{f.install(false);f.replaced=true;return false;},
                   [&]{return f.restore(true);})==RegionCommitResult::Fatal);
    check(f.restores==0 && f.binding==2); /* no unsafe pointer rollback */
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},[&]{
      f.restore(true);f.grids[0][0][0]=42;return true;
    })==RegionCommitResult::Fatal);
  }
  {
    PublicationRecoveryLatch quarantine;
    Fixture f;
    const auto result=f.commit([&]{return f.install(false);},[&]{return f.restore(true);});
    check(result==RegionCommitResult::RolledBack);
    if (result==RegionCommitResult::Fatal) quarantine.require_recovery();
    check(!quarantine.required() && f.unchanged());
  }
  {
    PublicationRecoveryLatch quarantine;
    Fixture f;
    const auto result=f.commit([&]{return f.install(false);},[&]{return f.restore(false);});
    check(result==RegionCommitResult::Fatal);
    if (result==RegionCommitResult::Fatal) quarantine.require_recovery();
    check(quarantine.required());
    int fallback=0;
    auto attempt=[&] {
      if (quarantine.required()) return false;
      ++fallback;
      return true;
    };
    check(!attempt() && fallback==0);
    // Model a new view/reservation while retaining the same session latch.
    MutationBatchGate gate;
    { UnboundNativeBoundary boundary(&gate); check(bool(boundary)); }
    check(!attempt() && fallback==0);
    quarantine.require_recovery();
    check(quarantine.required());
  }
  {
    PublicationRecoveryRegistry owners;
    check(!owners.serialization_blocked() && !owners.required(1));
    owners.require_recovery(17);
    check(owners.serialization_blocked() && owners.required(17) && !owners.required(18));
    { PublicationRecoveryLatch new_session; check(!new_session.required()); }
    // Same master, different object/session; new ID cannot authorize saving.
    check(owners.required(17) && owners.serialization_blocked());
    owners.require_recovery(17);
    check(!owners.required(18));
    owners.require_recovery(18);
    check(owners.required(17) && owners.required(18) && !owners.required(19));
  }
  {
    PublicationRecoveryRegistry owners;
    owners.require_recovery(0);
    check(owners.required(42) && owners.serialization_blocked());
  }
  {
    PublicationRecoveryRegistry owners;
    for (uint64_t i=1;i<=64;++i) owners.require_recovery(i);
    check(!owners.required(65));
    owners.require_recovery(65);
    check(owners.required(999) && owners.serialization_blocked());
  }
  {
    PublicationRecoveryEvidenceStore store;
    RecoveryEvidenceIdentity id{11,22,33,44,55,6,7,8};
    {
      Fixture f;
      check(f.commit([&]{return f.install(false);},[&]{return f.restore(false);})==
            RegionCommitResult::Fatal);
      auto evidence=f.tx.take_fatal_evidence();
      check(evidence.valid() && evidence.payload_bytes()==96);
      check(!f.tx.take_fatal_evidence().valid());
      check(store.retain(id,std::move(evidence)));
    }
    // Fixture and native-like storage no longer exist.
    check(store.inspect([&](const auto &identity,const auto &e) {
      check(identity.mesh_uid==22 && identity.window==55);
      check(e.grids.size()==2 && e.grids[0]==2 && e.grids[1]==0);
      check(e.original[0][0]==13 && e.original[2][0]==1);
      check(e.candidate[0][0]==100 && e.candidate[2][0]==106);
    }));
    Fixture later;
    check(later.commit([&]{return later.install(false);},[&]{return later.restore(false);})==
          RegionCommitResult::Fatal);
    auto evidence=later.tx.take_fatal_evidence();
    check(!store.retain(id,std::move(evidence)) && evidence.valid());
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},[&]{return f.restore(true);})==
          RegionCommitResult::RolledBack);
    check(!f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Committed);
    check(!f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    f.replaced=true;
    check(f.commit([&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Refused);
    check(!f.tx.take_fatal_evidence().valid());
  }
  {
    // Emulate BLI_getenv on MSVC: every successful read overwrites the
    // same buffer. Keep this regression on Linux CI as well.
    char buffer[128]{};
    const char *fault = "after_restore_verify";
    const char *audit = "1";
    const char *fixture = "1";
    const auto read = [&](const char *name) -> const char * {
      const char *value = nullptr;
      if (std::strcmp(name,"BLENDER_MULTIRES_PUBLICATION_FAULT_T1538")==0) value=fault;
      if (std::strcmp(name,"BLENDER_MULTIRES_SURFACE_AUDIT03")==0) value=audit;
      if (std::strcmp(name,"BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539")==0) value=fixture;
      if (std::strcmp(name,"BLENDER_MULTIRES_RECOVERY_DIR_T1539")==0) value="fixture/evidence";
      if (!value) return nullptr;
      std::strcpy(buffer,value);
      return buffer;
    };
    auto selection=select_recovery_fault(read,true);
    check(selection.requested && selection.fatal && selection.rebind);
    const auto path=recovery_directory(read);
    read("BLENDER_MULTIRES_SURFACE_AUDIT03");
    check(path=="fixture/evidence");
    fixture="0";
    selection=select_recovery_fault(read,true);
    check(selection.requested && !selection.fatal && !selection.rebind);
    fixture="1";audit="0";
    check(!select_recovery_fault(read,true).fatal);
    audit="1";
    check(!select_recovery_fault(read,false).fatal);
    fault="after_install";
    selection=select_recovery_fault(read,true);
    check(!selection.requested && !selection.fatal && selection.rebind);
    fault=nullptr;
    selection=select_recovery_fault(read,true);
    check(!selection.requested && !selection.fatal && !selection.rebind);
  }
  {
    Fixture f;
    // A later destination lookup modifies a previously checked original.
    // Refuse rather than overwrite it with an obsolete candidate.
    const auto result=f.tx.commit([&](int g) {
      if (g==0) f.grids[2][0][0]=42;
      return f.destination(g);
    });
    check(result==RegionCommitResult::Refused);
    check(f.grids[2][0][0]==42 && f.grids[0][0][0]==1);
    check(!f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    check(f.tx.commit([&](int g)->GridTriple* {
      if (g==0) throw 1;
      return f.destination(g);
    })==RegionCommitResult::Refused);
    check(f.unchanged());
  }
  {
    Fixture f;
    check(f.commit([&]()->bool { f.install(true); throw 1; },
                   [&]{return f.restore(true);})==RegionCommitResult::Fatal);
    check(f.restores==0 && f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},
                   [&]()->bool { f.restore(true); throw 1; })==RegionCommitResult::Fatal);
    check(f.unchanged() && f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    check(f.tx.commit_with_publication([&](int g)->GridTriple* {
      if (f.publishes) throw 1;
      return f.destination(g);
    },[&]{return f.install(true);},[&]{return f.restore(true);})==
          RegionCommitResult::Fatal);
    check(f.restores==0 && f.tx.take_fatal_evidence().valid());
  }
  {
    Fixture f;
    check(f.commit([&]{return f.install(false);},[&]{return f.restore(false);})==
          RegionCommitResult::Fatal);
    check(!f.tx.prepare(3,1,2,f.selected,2,4,
          [&](int g){return GridPayloadView{f.grids[g],1,2};},
          [](uint64_t i,int a){return float(100+i*3+a);}));
    check(f.tx.take_fatal_evidence().valid());
  }
  std::puts("T1538_PUBLICATION_TRANSACTION_PASS fatal_evidence_reprepare_guard=1");
}
