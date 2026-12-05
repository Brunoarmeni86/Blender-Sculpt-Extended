/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_multichannel_recovery_stage.hh"

namespace blender::bke::multires_journal {

/* R4.3 representation-aware detached images for native point Visibility
 * and legacy point Face Sets. Host-native 32-bit words, not disk format.
 * Preserve allocation presence and scalar metadata, including a uniform
 * Face Set ID even when ids is materialized. Implicit visibility inherits
 * the independently supplied coarse face bit. No native ownership here. */
enum class RecoveryEncoding : uint8_t { Implicit, Uniform, Materialized };
struct CategoricalRecoveryImage {
  RecoveryDomain domain{};
  RecoveryEncoding encoding{};
  int level=0, storage_version=0;
  int32_t scalar=0;
  std::vector<unsigned char> bytes;

  uint64_t sites() const
  {
    if (level<1 || level>13) return 0;
    const uint64_t side=(uint64_t(1)<<(level-1))+1;
    return side*side;
  }
  bool valid() const
  {
    const uint64_t n=sites();
    if (!n || storage_version!=0) return false;
    if (domain==RecoveryDomain::Visibility) {
      if (scalar!=0 && scalar!=1) return false;
      if (encoding==RecoveryEncoding::Implicit) return bytes.empty();
      return encoding==RecoveryEncoding::Materialized &&
             bytes.size()==((n+31)/32)*sizeof(uint32_t);
    }
    if (domain==RecoveryDomain::FaceSet) {
      if (encoding==RecoveryEncoding::Uniform) return bytes.empty();
      return encoding==RecoveryEncoding::Materialized &&
             bytes.size()==n*sizeof(int32_t);
    }
    return false;
  }
  /* Requires valid image and in-range index; never interpret padding bits
   * as logical visibility. Byte images are detached from native storage. */
  int32_t value(uint64_t i) const
  {
    if (encoding!=RecoveryEncoding::Materialized) return scalar;
    if (domain==RecoveryDomain::Visibility) {
      uint32_t word=0;
      std::memcpy(&word,bytes.data()+(i/32)*sizeof(word),sizeof(word));
      return int32_t((word>>(i%32))&1u);
    }
    int32_t id=0;
    std::memcpy(&id,bytes.data()+i*sizeof(id),sizeof(id));
    return id;
  }
  bool exact(const CategoricalRecoveryImage &b) const
  {
    return valid() && b.valid() && domain==b.domain && encoding==b.encoding &&
           level==b.level && storage_version==b.storage_version &&
           scalar==b.scalar && bytes==b.bytes;
  }
  bool semantic_equal(const CategoricalRecoveryImage &b) const
  {
    if (!valid() || !b.valid() || domain!=b.domain || level!=b.level ||
        storage_version!=b.storage_version) return false;
    if (encoding!=RecoveryEncoding::Materialized &&
        b.encoding!=RecoveryEncoding::Materialized) return scalar==b.scalar;
    for (uint64_t i=0;i<sites();++i)
      if (value(i)!=b.value(i)) return false;
    return true;
  }
};

/* A one-slot detached ownership exchange, useful for prototyping
 * absent <-> allocated transitions without a second copy of the old array.
 * No mutable borrowed pointers or native allocators. Caller owns exclusion
 * and generation publication. Exact independent oracle is mandatory:
 * semantic equivalence alone cannot authorize recovery of representation.
 */
class CategoricalStorageExchange {
  CategoricalRecoveryImage expected_, candidate_;
  bool ready_=false;
 public:
  bool prepare(CategoricalRecoveryImage original,
               CategoricalRecoveryImage candidate,
               const CategoricalRecoveryImage &independent)
  {
    ready_=false;
    if (!original.valid() || !candidate.exact(independent) ||
        original.domain!=candidate.domain || original.level!=candidate.level ||
        original.storage_version!=candidate.storage_version ||
        (original.domain==RecoveryDomain::Visibility &&
         original.scalar!=candidate.scalar)) return false;
    expected_=std::move(original);
    candidate_=std::move(candidate);
    ready_=true;
    return true;
  }

  /* Bind the independently captured original at prepare; caller can move
   * its image rather than duplicate it. Single-use even on refusal. On
   * success retain the original live allocation for a later coordinated
   * rollback; no array allocation in the exchange itself. */
  bool exchange(CategoricalRecoveryImage &live)
  {
    if (!ready_) return false;
    ready_=false;
    if (!live.exact(expected_)) return false;
    using std::swap;
    swap(live,candidate_);
    expected_=CategoricalRecoveryImage{};
    return true;
  }
  const CategoricalRecoveryImage &retained() const { return candidate_; }
};
}  // namespace blender::bke::multires_journal
