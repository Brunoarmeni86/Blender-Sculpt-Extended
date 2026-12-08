/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_multichannel_recovery_stage.hh"
#include <cstdlib>
#include <cstdio>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
struct Fixture {
  RecoveryScope scope{1,2,3,4};
  std::array<std::array<unsigned char,8>,7> live{}, candidate{}, reference{};
  std::vector<RecoveryPageKey> keys;
  std::vector<RecoveryPageInput> inputs;
  Fixture() {
    for (size_t i=0;i<live.size();++i) {
      live[i].fill(static_cast<unsigned char>(i+1));
      candidate[i].fill(static_cast<unsigned char>(i+20));
      reference[i]=candidate[i];
      RecoveryPageKey key{static_cast<RecoveryDomain>(i%6),i+10,7};
      keys.push_back(key);
      inputs.push_back({{key,i+1,live[i].data(),live[i].size()},
                        candidate[i].data(),reference[i].data(),
                        candidate[i].size(),reference[i].size()});
    }
  }
  std::vector<RecoveryPageView> views() {
    std::vector<RecoveryPageView> v;
    for (const auto &p:inputs) v.push_back(p.live);
    return v;
  }
  bool unchanged() {
    for(size_t i=0;i<live.size();++i)
      for(auto x:live[i]) if(x!=i+1) return false;
    return true;
  }
};
int main() {
  for(size_t fault=0;fault<=7;++fault) {
    Fixture f; MultiChannelRecoveryStage s;
    check(s.prepare(f.scope,f.keys,f.inputs));
    check(s.page_count()==7 && s.payload_bytes()==112);
    auto v=f.views(); std::reverse(v.begin(),v.end());
    auto r=s.commit(f.scope,v,fault);
    check(r==(fault?MultiRecoveryResult::RolledBack:MultiRecoveryResult::Committed));
    check(fault?f.unchanged():f.live==f.candidate);
    check(s.commit(f.scope,v)==MultiRecoveryResult::Refused);
  }
  for(int fault=0;fault<12;++fault) {
    Fixture f; MultiChannelRecoveryStage s;
    if(fault==0) f.keys.pop_back();
    if(fault==1) f.keys[1]=f.keys[0];
    if(fault==2) f.reference[3][2]=99;
    if(fault==3) f.inputs[1].live.data=f.inputs[0].live.data;
    if(fault==4) f.inputs[0].live.generation=0;
    if(fault==6) --f.inputs[0].candidate_bytes;
    if(fault==7) --f.inputs[0].independent_bytes;
    if(fault==8) f.inputs[0].independent=f.inputs[0].candidate;
    if(fault==9) f.inputs[0].independent=f.inputs[0].live.data;
    if(fault==10) f.inputs[0].candidate=f.inputs[0].live.data;
    if(fault==11) f.inputs[0].live.generation=std::numeric_limits<uint64_t>::max();
    check(!s.prepare(f.scope,f.keys,f.inputs,fault==5?111:128));
    check(f.unchanged());
  }
  for(int fault=0;fault<4;++fault) {
    Fixture f; MultiChannelRecoveryStage s;
    check(s.prepare(f.scope,f.keys,f.inputs));
    auto v=f.views(); auto scope=f.scope;
    if(fault==0) ++scope.topology;
    if(fault==1) ++v[3].generation;
    if(fault==2) v[2].bytes=7;
    if(fault==3) f.live[3][0]=42;
    check(s.commit(scope,v)==MultiRecoveryResult::Refused);
    check(f.live[0][0]==1 && f.live[6][0]==7);
  }
  {
    Fixture f; MultiChannelRecoveryStage s;
    check(s.prepare(f.scope,f.keys,f.inputs));
    check(s.commit(f.scope,f.views(),3,true)==MultiRecoveryResult::Fatal);
    check(s.fatal() && !s.prepare(f.scope,f.keys,f.inputs));
    size_t n=0;
    check(s.inspect_fatal([&](auto scope,auto key,auto generation,const auto &old,const auto &next) {
      check(scope==f.scope && generation==key.channel-9);
      check(old.size()==8 && next.size()==8 && old[0]==generation &&
            next[0]==generation+19); ++n;
    }));
    check(n==7);
  }
  std::puts("AUDIT13_MULTICHANNEL_STAGE_PASS");
}
