/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_local_publication_receipt.hh"
#include <cstdio>
#include <cstdlib>
#include <type_traits>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
static_assert(!std::is_copy_constructible_v<LocalPublicationReceipt>);
static_assert(!std::is_move_constructible_v<LocalPublicationReceipt>);
struct Fixture {
  LifetimeWitness graph{true}, mesh{true}, ccg{true}, pbvh{true};
  LocalPublicationSnapshot snapshot;
  Fixture() {
    snapshot.scope={{1,2,3},4,5,6,7,8,9,10,11,
                    LocalPublicationSource::ShapeKey,LocalPublicationPath::CopyThenGeometry};
    snapshot.views={graph.observe(),mesh.observe(),ccg.observe(),pbvh.observe()};
    snapshot.observed_writes={1,2,3,4,5,6,7,8};
    snapshot.payloads.committed={101,102,103,104,105,106,107,108};
    snapshot.payloads.consumed=snapshot.payloads.committed;
    snapshot.payloads.writer_coverage=all_protected_payloads;
    snapshot.payloads.input_coverage=all_protected_payloads;
    snapshot.composition_revision=12; snapshot.target=.5f;
    snapshot.viewport=snapshot.complete_inputs=snapshot.sole_cause=
        snapshot.clean_publication=snapshot.exclusive_boundary=true;
  }
};
int main()
{
  {
    Fixture f; LocalPublicationReceipt r;
    check(r.issue(f.snapshot)&&r.check_copy(f.snapshot)&&r.check_geometry(f.snapshot));
    check(r.acknowledge(f.snapshot,true,true));
    check(r.phase()==LocalPublicationPhase::Consumed);
    check(!r.acknowledge(f.snapshot,true,true)&&!r.issue(f.snapshot));
    check(r.phase()==LocalPublicationPhase::Consumed);
  }
  {
    Fixture f; LocalPublicationReceipt r;
    f.snapshot.scope.path=LocalPublicationPath::GeometryOnly;
    check(r.issue(f.snapshot)&&r.check_geometry(f.snapshot)&&r.acknowledge(f.snapshot,true,true));
  }
  for(int fault=0;fault<23;++fault) {
    Fixture f; LocalPublicationReceipt r;
    LifetimeWitness replacement{true};
    check(r.issue(f.snapshot)&&r.check_copy(f.snapshot));
    auto now=f.snapshot;
    switch(fault) {
      case 0: ++now.scope.owner.object; break;
      case 1: ++now.scope.owner.mesh; break;
      case 2: ++now.scope.owner.modifier; break;
      case 3: ++now.scope.graph; break;
      case 4: ++now.scope.evaluation_batch; break;
      case 5: ++now.scope.graph_relations; break;
      case 6: ++now.scope.owner_epoch; break;
      case 7: ++now.scope.view_epoch; break;
      case 8: ++now.scope.source_id; break;
      case 9: ++now.scope.source_member; break;
      case 10: ++now.scope.publication_serial; break;
      case 11: ++now.observed_writes[7]; break;
      case 12: ++now.composition_revision; break;
      case 13: now.target=.25f; break;
      case 14: now.viewport=false; break;
      case 15: now.complete_inputs=false; break;
      case 16: now.sole_cause=false; break;
      case 17: now.clean_publication=false; break;
      case 18: now.exclusive_boundary=false; break;
      case 19: f.ccg.retire(); break;
      case 20: now.views[3]=replacement.observe(); break;
      case 21: now.scope.source=LocalPublicationSource::LayerWeight; break;
      case 22: now.scope.path=LocalPublicationPath::GeometryOnly; break;
    }
    check(!r.check_geometry(now));
    check(r.phase()==LocalPublicationPhase::Revoked);
    check(!r.check_geometry(f.snapshot)&&!r.issue(f.snapshot));
  }
  for(int fault=0;fault<6;++fault) {
    Fixture f; LocalPublicationReceipt r;
    if(fault==0) f.snapshot.observed_writes[0]=0;
    if(fault==1) f.snapshot.views[0]={};
    if(fault==2) f.snapshot.target=std::numeric_limits<float>::quiet_NaN();
    if(fault==3) f.snapshot.scope.publication_serial=0;
    if(fault==4) f.snapshot.observed_writes[1]=std::numeric_limits<uint64_t>::max();
    if(fault==5) f.graph.retire();
    check(!r.issue(f.snapshot)&&r.phase()==LocalPublicationPhase::Revoked);
  }
  for(int fault=0;fault<5;++fault) {
    Fixture f; LocalPublicationReceipt r;
    check(r.issue(f.snapshot));
    if(fault==0) check(!r.check_geometry(f.snapshot));
    else if(fault==1) { check(r.check_copy(f.snapshot)); check(!r.check_copy(f.snapshot)); }
    else {
      check(r.check_copy(f.snapshot)&&r.check_geometry(f.snapshot));
      if(fault==4) f.pbvh.retire();
      check(!r.acknowledge(f.snapshot,fault!=2,fault!=3));
    }
    check(r.phase()==LocalPublicationPhase::Revoked);
  }
  /* All eight domains, including explicit known absence, require independent
   * revision evidence; pre-write observation alone is insufficient. */
  for (size_t domain=0;domain<protected_payload_count;++domain) {
    for (int fault=0;fault<5;++fault) {
      Fixture f; LocalPublicationReceipt r;
      auto &p=f.snapshot.payloads;
      if(fault==0) p.consumed[domain]--;
      if(fault==1) p.committed[domain]=p.consumed[domain]=0;
      if(fault==2) p.committed[domain]=p.consumed[domain]=UINT64_MAX;
      if(fault==3) p.writer_coverage &= ~(uint32_t(1)<<domain);
      if(fault==4) p.input_coverage &= ~(uint32_t(1)<<domain);
      check(!r.issue(f.snapshot)&&r.phase()==LocalPublicationPhase::Revoked);
    }
    Fixture f; LocalPublicationReceipt r;
    check(r.issue(f.snapshot)&&r.check_copy(f.snapshot));
    auto now=f.snapshot;
    ++now.payloads.committed[domain];
    ++now.payloads.consumed[domain];
    check(now.payloads.current());
    check(!r.check_geometry(now)&&r.phase()==LocalPublicationPhase::Revoked);
  }
  {
    Fixture f; LocalPublicationReceipt r;
    check(r.issue(f.snapshot)&&r.check_copy(f.snapshot)&&r.check_geometry(f.snapshot));
    auto now=f.snapshot;
    --now.payloads.consumed[size_t(ProtectedPayload::GridMask)];
    check(!r.acknowledge(now,true,true)&&r.phase()==LocalPublicationPhase::Revoked);
  }
  {
    Fixture f;
    auto p=f.snapshot.payloads;
    check(selective_copy_shadow(p,true)==0);
    check(selective_copy_shadow(p,false)==all_protected_payloads);
    const auto both=payload_bit(ProtectedPayload::Displacement)|payload_bit(ProtectedPayload::Visibility);
    for (size_t i=0;i<protected_payload_count;++i) {
      auto stale=p;
      --stale.consumed[i];
      const auto domain=static_cast<ProtectedPayload>(i);
      uint32_t expected=payload_bit(domain);
      if (domain==ProtectedPayload::Layout) expected=all_protected_payloads;
      if (expected&both) expected|=both;
      check(selective_copy_shadow(stale,true)==expected);
      stale.consumed[i]=0;
      check(selective_copy_shadow(stale,true)==all_protected_payloads);
      stale=p;
      stale.writer_coverage &= ~payload_bit(domain);
      check(selective_copy_shadow(stale,true)==all_protected_payloads);
      stale=p;
      stale.input_coverage &= ~payload_bit(domain);
      check(selective_copy_shadow(stale,true)==all_protected_payloads);
    }
    p.consumed[size_t(ProtectedPayload::Colors)]--;
    p.consumed[size_t(ProtectedPayload::GridMask)]--;
    check(selective_copy_shadow(p,true)==
          (payload_bit(ProtectedPayload::Colors)|payload_bit(ProtectedPayload::GridMask)));
  }
  {
    std::array<uint64_t,protected_payload_count> a{1,2,3,4,5,6,7,8};
    auto b=a;
    b[size_t(ProtectedPayload::GridMask)]=9;
    b[size_t(ProtectedPayload::Colors)]=0;
    b[size_t(ProtectedPayload::FaceSets)]=1;
    const auto delta=observed_payload_delta(a,b);
    check(delta.changed==payload_bit(ProtectedPayload::GridMask));
    check(delta.unknown==(payload_bit(ProtectedPayload::Colors)|payload_bit(ProtectedPayload::FaceSets)));
    check(observed_payload_delta(a,a).changed==0);
    check(selective_copy_shadow(EvaluatedPayloadProof{},false)==all_protected_payloads);
  }
  std::puts("AUDIT12_LOCAL_PUBLICATION_RECEIPT_PASS");
}
