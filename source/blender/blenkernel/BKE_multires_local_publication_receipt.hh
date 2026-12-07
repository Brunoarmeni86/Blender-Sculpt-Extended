/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_lifetime_witness.hh"
#include "BKE_multires_owner_registry.hh"
#include <array>
#include <cmath>

namespace blender::bke::multires_journal {

/* Scratch protocol for an already published local composition.
 * These are observations, NOT leases or native revision authority.
 * Graph integration must independently prove sole cause, complete inputs,
 * current evaluation ownership, serialization and downstream scheduling.
 * No cache retention decision is made by this header in native Blender. */
enum class LocalPublicationPath : uint8_t { CopyThenGeometry, GeometryOnly };
enum class LocalPublicationPhase : uint8_t {
  Empty, Issued, CopyChecked, GeometryChecked, Consumed, Revoked
};
enum class LocalPublicationSource : uint8_t { ShapeKey, LayerWeight, LayerVisibility };
struct LocalPublicationScope {
  multires_owner::Key owner{};
  uint64_t graph=0, evaluation_batch=0, graph_relations=0, owner_epoch=0, view_epoch=0;
  uint64_t source_id=0, source_member=0, publication_serial=0;
  LocalPublicationSource source=LocalPublicationSource::ShapeKey;
  LocalPublicationPath path=LocalPublicationPath::CopyThenGeometry;
  bool valid() const {
    return owner.valid() && graph && evaluation_batch && graph_relations &&
           owner_epoch && view_epoch && source_id && source_member && publication_serial &&
           static_cast<unsigned>(source)<=static_cast<unsigned>(LocalPublicationSource::LayerVisibility) &&
           static_cast<unsigned>(path)<=static_cast<unsigned>(LocalPublicationPath::GeometryOnly);
  }
  bool operator==(const LocalPublicationScope &b) const {
    return owner==b.owner && graph==b.graph && evaluation_batch==b.evaluation_batch &&
           graph_relations==b.graph_relations && owner_epoch==b.owner_epoch &&
           view_epoch==b.view_epoch && source_id==b.source_id &&
           source_member==b.source_member && publication_serial==b.publication_serial &&
           source==b.source && path==b.path;
  }
};
using LocalViewWitness = std::weak_ptr<const LifetimeWitness::State>;
inline bool same_live_witness(const LocalViewWitness &a,const LocalViewWitness &b)
{
  const auto state=a.lock();
  return state && state->generation && state->alive.load(std::memory_order_acquire) &&
         !a.owner_before(b) && !b.owner_before(a);
}
/* Protected master domains are not the mutable composition coordinates.
 * Both committed and actually consumed revisions must be independently
 * witnessed by the native adapter. Zero means unknown, even for an absent
 * layer (a known absence needs its own revision). Notification epochs,
 * matching pointers and queued graph tags cannot fill these arrays.
 * This remains a scratch admission contract, not native writer coverage. */
enum class ProtectedPayload : uint8_t {
  Layout, GridMask, BaseMask, Displacement, LayerPayload, Colors, FaceSets, Visibility, Count
};
inline constexpr size_t protected_payload_count = size_t(ProtectedPayload::Count);
inline constexpr uint32_t all_protected_payloads = (uint32_t(1) << protected_payload_count) - 1;
struct EvaluatedPayloadProof {
  std::array<uint64_t, protected_payload_count> committed{}, consumed{};
  uint32_t writer_coverage=0, input_coverage=0;
  bool current() const {
    if (writer_coverage!=all_protected_payloads || input_coverage!=all_protected_payloads) {
      return false;
    }
    for (size_t i=0;i<protected_payload_count;++i) {
      if (!committed[i] || committed[i]==std::numeric_limits<uint64_t>::max() ||
          committed[i]!=consumed[i]) {
        return false;
      }
    }
    return true;
  }
  bool matches(const EvaluatedPayloadProof &now) const {
    return current() && now.current() && committed==now.committed && consumed==now.consumed;
  }
};

/* A10.12 shadow copy plan: unknown or mismatched layout always needs the
 * ordinary full copy. Native adapters must independently establish the
 * scope and exclusive ownership; this is not a permission to skip a copy.
 * MDisps owns both displacement and native visibility, so the two domains
 * are coupled at the current storage granularity. */
inline constexpr uint32_t payload_bit(ProtectedPayload p)
{
  return uint32_t(1) << size_t(p);
}
/* Observe changes in native write-attempt tokens without manufacturing
 * committed/consumed proof. Equal nonzero tokens do not prove coverage. */
struct ObservedPayloadDelta {
  uint32_t changed=0, unknown=0;
};
inline ObservedPayloadDelta observed_payload_delta(
    const std::array<uint64_t,protected_payload_count> &before,
    const std::array<uint64_t,protected_payload_count> &after)
{
  ObservedPayloadDelta out;
  for (size_t i=0;i<protected_payload_count;++i) {
    const auto a=before[i],b=after[i];
    const uint32_t bit=uint32_t(1)<<i;
    if (!a || !b || a==std::numeric_limits<uint64_t>::max() ||
        b==std::numeric_limits<uint64_t>::max() || b<a) out.unknown|=bit;
    else if (a!=b) out.changed|=bit;
  }
  return out;
}

inline uint32_t selective_copy_shadow(const EvaluatedPayloadProof &proof, bool scope_verified)
{
  if (!scope_verified || proof.writer_coverage != all_protected_payloads ||
      proof.input_coverage != all_protected_payloads) {
    return all_protected_payloads;
  }
  uint32_t changed = 0;
  for (size_t i = 0; i < protected_payload_count; ++i) {
    const auto a = proof.committed[i], b = proof.consumed[i];
    if (!a || !b || a == std::numeric_limits<uint64_t>::max() ||
        b == std::numeric_limits<uint64_t>::max()) {
      return all_protected_payloads;
    }
    if (a != b) {
      changed |= uint32_t(1) << i;
    }
  }
  if (changed & payload_bit(ProtectedPayload::Layout)) {
    return all_protected_payloads;
  }
  constexpr uint32_t native_mdisps = payload_bit(ProtectedPayload::Displacement) |
                                     payload_bit(ProtectedPayload::Visibility);
  if (changed & native_mdisps) {
    changed |= native_mdisps;
  }
  return changed;
}

struct LocalPublicationSnapshot {
  LocalPublicationScope scope{};
  /* graph, evaluated mesh, CCG, PBVH. A native mesh/graph witness must
   * be supplied by future integration; a pointer address is insufficient. */
  std::array<LocalViewWitness,4> views{};
  /* Layout + all seven observed master domains. Zero is unknown.
   * Equal tokens alone are never evidence of complete writer coverage. */
  std::array<uint64_t,8> observed_writes{};
  EvaluatedPayloadProof payloads{};
  uint64_t composition_revision=0;
  float target=0;
  bool viewport=false, complete_inputs=false, sole_cause=false,
       clean_publication=false, exclusive_boundary=false;
  bool valid() const {
    if (!scope.valid() || !composition_revision || !std::isfinite(target) ||
        !viewport || !complete_inputs || !sole_cause ||
        !clean_publication || !exclusive_boundary || !payloads.current()) return false;
    for (const auto &v:views) if (!same_live_witness(v,v)) return false;
    for (auto v:observed_writes)
      if (!v || v==std::numeric_limits<uint64_t>::max()) return false;
    return true;
  }
  bool matches(const LocalPublicationSnapshot &now) const {
    if (!valid() || !now.valid() || !(scope==now.scope) ||
        observed_writes!=now.observed_writes || !payloads.matches(now.payloads) ||
        composition_revision!=now.composition_revision || target!=now.target) return false;
    for (size_t i=0;i<views.size();++i)
      if (!same_live_witness(views[i],now.views[i])) return false;
    return true;
  }
};
class LocalPublicationReceipt {
  LocalPublicationSnapshot issued_{};
  LocalPublicationPhase phase_=LocalPublicationPhase::Empty;
  bool check(LocalPublicationPhase expected,const LocalPublicationSnapshot &now) {
    if (phase_!=expected || !issued_.matches(now)) {
      revoke();
      return false;
    }
    return true;
  }
 public:
  LocalPublicationReceipt()=default;
  LocalPublicationReceipt(const LocalPublicationReceipt &)=delete;
  LocalPublicationReceipt &operator=(const LocalPublicationReceipt &)=delete;
  LocalPublicationPhase phase() const { return phase_; }
  void revoke() {
    /* Terminal decisions cannot be resurrected or reused. */
    if (phase_!=LocalPublicationPhase::Consumed) phase_=LocalPublicationPhase::Revoked;
  }
  bool issue(const LocalPublicationSnapshot &snapshot) {
    if (phase_!=LocalPublicationPhase::Empty || !snapshot.valid()) {
      revoke();
      return false;
    }
    issued_=snapshot;
    phase_=LocalPublicationPhase::Issued;
    return true;
  }
  /* A successful check is provisional, never a global recalc clear.
   * Caller must still be able to perform ordinary teardown if a later
   * phase refuses. Never carry a raw borrowed pointer through phases. */
  bool check_copy(const LocalPublicationSnapshot &now) {
    if (issued_.scope.path!=LocalPublicationPath::CopyThenGeometry) {
      revoke(); return false;
    }
    if (!check(LocalPublicationPhase::Issued,now)) return false;
    phase_=LocalPublicationPhase::CopyChecked;
    return true;
  }
  bool check_geometry(const LocalPublicationSnapshot &now) {
    const auto expected=issued_.scope.path==LocalPublicationPath::CopyThenGeometry ?
        LocalPublicationPhase::CopyChecked : LocalPublicationPhase::Issued;
    if (!check(expected,now)) return false;
    phase_=LocalPublicationPhase::GeometryChecked;
    return true;
  }
  /* Acknowledge only after the actual operation has synchronized evaluated
   * controls and maintained downstream scheduling. Any failure means normal
   * evaluation, not a partially successful cache reuse. */
  bool acknowledge(const LocalPublicationSnapshot &now,
                   bool evaluated_controls_current,
                   bool downstream_scheduled)
  {
    if (!check(LocalPublicationPhase::GeometryChecked,now)) return false;
    if (!evaluated_controls_current || !downstream_scheduled) {
      revoke(); return false;
    }
    phase_=LocalPublicationPhase::Consumed;
    return true;
  }
};
}  // namespace blender::bke::multires_journal
