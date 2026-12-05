/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_categorical_recovery_image.hh"
#include <cstdlib>
#include <cstdio>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
static CategoricalRecoveryImage visibility(int fallback,bool allocated,uint32_t word)
{
  CategoricalRecoveryImage p{RecoveryDomain::Visibility,
      allocated?RecoveryEncoding::Materialized:RecoveryEncoding::Implicit,2,0,fallback,{}};
  if(allocated) {
    p.bytes.resize(sizeof(word));
    std::memcpy(p.bytes.data(),&word,sizeof(word));
  }
  return p;
}
static CategoricalRecoveryImage faceset(int id,bool allocated)
{
  CategoricalRecoveryImage p{RecoveryDomain::FaceSet,
      allocated?RecoveryEncoding::Materialized:RecoveryEncoding::Uniform,2,0,id,{}};
  if(allocated) {
    p.bytes.resize(9*sizeof(int32_t));
    for(size_t i=0;i<9;++i) {
      int32_t v=id; std::memcpy(p.bytes.data()+i*sizeof(v),&v,sizeof(v));
    }
  }
  return p;
}
int main()
{
  {
    auto absent=visibility(0,false,0), zero=visibility(0,true,0);
    check(absent.valid() && zero.valid() && absent.semantic_equal(zero) && !absent.exact(zero));
    auto padded=visibility(0,true,0xfffffe00u);
    check(padded.semantic_equal(zero) && !padded.exact(zero));
    check(!absent.semantic_equal(visibility(1,false,0)));
    check(visibility(1,false,0).semantic_equal(visibility(1,true,511)));
    auto malformed=zero; malformed.bytes.pop_back(); check(!malformed.valid());
    malformed=zero; malformed.scalar=2; check(!malformed.valid());
    malformed=zero; malformed.storage_version=1; check(!malformed.valid());
  }
  {
    auto uniform=faceset(7,false), full=faceset(7,true);
    check(uniform.semantic_equal(full) && !uniform.exact(full));
    auto mixed=full; int32_t id=42; std::memcpy(mixed.bytes.data()+4,&id,4);
    check(!mixed.semantic_equal(uniform));
    auto metadata=full; metadata.scalar=11;
    check(metadata.semantic_equal(full) && !metadata.exact(full));
    metadata.storage_version=1; check(!metadata.valid());
    auto wrong=full; wrong.level=3; check(!wrong.valid());
  }
  {
    auto original=visibility(0,false,0), live=original;
    auto target=visibility(0,true,17);
    CategoricalStorageExchange tx;
    check(!tx.prepare(original,target,visibility(0,true,18)));
    check(!tx.prepare(original,visibility(1,true,17),visibility(1,true,17)));
    check(tx.prepare(original,target,target));
    auto stale=visibility(0,true,0);
    check(!tx.exchange(stale));
    check(!tx.exchange(live));  // stale refusal consumes the proposal
    check(tx.prepare(original,target,target));
    check(tx.exchange(live) && live.exact(target) && tx.retained().exact(original));
    check(!tx.exchange(live));
    CategoricalStorageExchange rollback;
    check(rollback.prepare(live,tx.retained(),original));
    check(rollback.exchange(live) && live.exact(original));
  }
  {
    auto original=faceset(12,true), target=faceset(12,false), live=original;
    CategoricalStorageExchange tx;
    check(tx.prepare(original,target,target));
    const auto *old_data=live.bytes.data();
    check(tx.exchange(live) && live.exact(target));
    check(tx.retained().bytes.data()==old_data);
  }
  std::puts("AUDIT13_CATEGORICAL_STORAGE_PASS");
}
