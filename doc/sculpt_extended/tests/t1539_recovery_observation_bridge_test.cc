/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_recovery_observation_bridge.hh"
#include <cstdlib>
#include <cstdio>
using namespace blender::bke::multires_journal;
using blender::bke::multires_owner::MasterWriteObservations;
static void check(bool b) { if (!b) std::abort(); }
struct Fixture {
  RecoveryScope scope{1,2,3,4};
  MasterWriteObservations master;
  std::array<unsigned char,4> old{{1,2,3,4}}, candidate{{5,6,7,8}}, oracle=candidate;
  RecoveryPageKey key{RecoveryDomain::Mask,1,7};
  RecoveryDependencies deps=recovery_domain_bit(RecoveryDomain::Mask) |
                            recovery_domain_bit(RecoveryDomain::Visibility);
  Fixture() { master.before_layout_change(); }
  RecoveryPageView view() {
    return {key,observe_recovery(scope,master,deps).epoch(key.domain),old.data(),old.size()};
  }
  bool prepare(ObservedRecoveryStage &stage) {
    return stage.prepare(scope,master,deps,{key},{{view(),candidate.data(),oracle.data(),
                                                  candidate.size(),oracle.size()}});
  }
};
int main() {
  for(int fault=0;fault<8;++fault) {
    Fixture f; ObservedRecoveryStage s;
    check(f.prepare(s));
    if(fault==1) f.master.before_grid_mask_write();
    if(fault==2) f.master.before_visibility_write();
    if(fault==3) f.master.before_layout_change();
    if(fault==4) ++f.scope.owner;
    if(fault==5) f.master.before_base_mask_write();
    if(fault==6) f.master.before_color_write();
    auto v=f.view();
    if(fault==7) ++v.generation;
    auto r=s.commit(f.scope,f.master,{v});
    bool pass=fault==0||fault==5||fault==6;
    check(r==(pass?MultiRecoveryResult::Committed:MultiRecoveryResult::Refused));
    check(f.old[0]==(pass?5:1));
    check(s.commit(f.scope,f.master,{v})==MultiRecoveryResult::Refused);
  }
  {
    Fixture f; ObservedRecoveryStage s;
    f.key.domain=RecoveryDomain::BaseMask;
    check(!f.prepare(s)); // missing required write dependency
    f.deps=recovery_domain_bit(RecoveryDomain::BaseMask);
    check(f.prepare(s)); f.master.before_grid_mask_write();
    check(s.commit(f.scope,f.master,{f.view()})==MultiRecoveryResult::Committed);
  }
  {
    Fixture f; ObservedRecoveryStage s; MasterWriteObservations other;
    other.before_layout_change();
    check(f.prepare(s));
    check(s.commit(f.scope,other,{f.view()})==MultiRecoveryResult::Refused);
    check(f.old[0]==1);
    MasterWriteObservations unknown;
    check(!s.prepare(f.scope,unknown,f.deps,{f.key},{{f.view(),f.candidate.data(),f.oracle.data(),4,4}}));
  }
  {
    Fixture f; ObservedRecoveryStage s;
    check(f.prepare(s));
    check(s.commit(f.scope,f.master,{f.view()},1,true)==MultiRecoveryResult::Fatal);
    check(!f.prepare(s));
    check(s.inspect_fatal([](auto,auto,auto,const auto &old,const auto &next) {
      check(old[0]==1 && next[0]==5);
    }));
  }
  {
    Fixture f;
    const auto tokens=f.master.observed_tokens();
    const auto stamp=observe_recovery(f.scope,f.master,recovery_all_domains);
    check(stamp.valid() && stamp.observed_layout==tokens[0]);
    for(size_t i=0;i<recovery_domain_count;++i) {
      check(stamp.epochs[i]==tokens[size_t(recovery_receipt_payloads[i])]);
      check(recovery_dependencies_from_receipt(payload_bit(recovery_receipt_payloads[i]))==
            (RecoveryDependencies(1)<<i));
    }
    check(recovery_dependencies_from_receipt(all_protected_payloads)==recovery_all_domains);
    auto invalid=stamp;
    invalid.epochs[0]=std::numeric_limits<uint64_t>::max();
    check(!invalid.valid() && !stamp.matches(invalid));
  }
  std::puts("AUDIT13_OBSERVATION_BRIDGE_PASS");
}
