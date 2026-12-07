/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_multichannel_recovery_stage.hh"
#include "BKE_multires_master_write_observations.hh"
#include "BKE_multires_local_publication_receipt.hh"

namespace blender::bke::multires_journal {

/* R4.2 diagnostic bridge. Observations invalidate a proposal; they cannot
 * prove absence of uninstrumented writes, ownership or lifetime. The caller
 * must serialize reads/writes and provide independent dependencies and
 * exact byte evidence. Never initialize missing epochs by pretending to write. */
inline constexpr size_t recovery_domain_count = 7;
using RecoveryDependencies = uint32_t;
inline constexpr RecoveryDependencies recovery_domain_bit(RecoveryDomain domain)
{
  const auto i = static_cast<unsigned>(domain);
  return i < recovery_domain_count ? RecoveryDependencies(1) << i : 0;
}
inline constexpr RecoveryDependencies recovery_all_domains =
    (RecoveryDependencies(1) << recovery_domain_count) - 1;

/* The receipt uses layout + seven master payloads; recovery uses a
 * different domain ordering. Share one explicit mapping, never a cast. */
inline constexpr std::array<ProtectedPayload,recovery_domain_count> recovery_receipt_payloads{
    ProtectedPayload::Displacement,ProtectedPayload::LayerPayload,ProtectedPayload::Colors,
    ProtectedPayload::GridMask,ProtectedPayload::FaceSets,ProtectedPayload::Visibility,
    ProtectedPayload::BaseMask};
inline RecoveryDependencies recovery_dependencies_from_receipt(uint32_t payloads)
{
  RecoveryDependencies out=0;
  for (size_t i=0;i<recovery_domain_count;++i) {
    if (payloads & payload_bit(recovery_receipt_payloads[i])) out|=RecoveryDependencies(1)<<i;
  }
  return out;
}

struct RecoveryObservationStamp {
  RecoveryScope scope{};
  RecoveryDependencies dependencies = 0;
  uint64_t observed_layout = 0;
  std::array<uint64_t, recovery_domain_count> epochs{};

  bool valid() const {
    if (!scope.valid() || !observed_layout ||
        observed_layout==std::numeric_limits<uint64_t>::max() || !dependencies ||
        (dependencies & ~recovery_all_domains)) return false;
    for (size_t i=0;i<epochs.size();++i)
      if ((dependencies & (RecoveryDependencies(1)<<i)) &&
          (!epochs[i] || epochs[i]==std::numeric_limits<uint64_t>::max())) return false;
    return true;
  }
  bool matches(const RecoveryObservationStamp &now) const {
    if (!valid() || !now.valid() || !(scope==now.scope) ||
        dependencies!=now.dependencies || observed_layout!=now.observed_layout) return false;
    for (size_t i=0;i<epochs.size();++i)
      if ((dependencies & (RecoveryDependencies(1)<<i)) && epochs[i]!=now.epochs[i]) return false;
    return true;
  }
  uint64_t epoch(RecoveryDomain d) const {
    const auto bit = recovery_domain_bit(d);
    return bit && (dependencies & bit) ? epochs[static_cast<size_t>(d)] : 0;
  }
};
inline RecoveryObservationStamp observe_recovery(
    const RecoveryScope &scope,
    const multires_owner::MasterWriteObservations &master,
    RecoveryDependencies dependencies)
{
  RecoveryObservationStamp result;
  result.scope=scope;
  result.dependencies=dependencies;
  const auto tokens=master.observed_tokens();
  result.observed_layout=tokens[size_t(ProtectedPayload::Layout)];
  for (size_t i=0;i<recovery_domain_count;++i)
    result.epochs[i]=tokens[size_t(recovery_receipt_payloads[i])];
  return result;
}

/* Scratch fixture wrapper over the exact byte stage. Required dependencies
 * include reads (e.g. Mask and Visibility while editing Displacement), not
 * only the written pages. A disjoint unrelated domain need not invalidate
 * a proposal. All domains are optional only if independently excluded.
 * No writable acquisition/epoch advancement here; native integration needs
 * a transaction-issued write token and complete writer exclusion. */
class ObservedRecoveryStage {
  MultiChannelRecoveryStage stage_;
  RecoveryObservationStamp stamp_{};
  bool ready_=false;
 public:
  bool prepare(const RecoveryScope &scope,
               const multires_owner::MasterWriteObservations &master,
               RecoveryDependencies dependencies,
               const std::vector<RecoveryPageKey> &required,
               const std::vector<RecoveryPageInput> &inputs,
               size_t budget=MultiChannelRecoveryStage::max_payload)
  {
    ready_=false;
    const auto before=observe_recovery(scope,master,dependencies);
    if (!before.valid()) return false;
    for (const auto &p:inputs) {
      if (!before.epoch(p.live.key.domain) ||
          p.live.generation!=before.epoch(p.live.key.domain)) return false;
    }
    if (!stage_.prepare(scope,required,inputs,budget)) return false;
    if (!before.matches(observe_recovery(scope,master,dependencies))) return false;
    stamp_=before;
    ready_=true;
    return true;
  }
  MultiRecoveryResult commit(const RecoveryScope &scope,
                             const multires_owner::MasterWriteObservations &master,
                             const std::vector<RecoveryPageView> &live,
                             size_t fail_after=0,bool fail_restore=false)
  {
    if (!ready_) return MultiRecoveryResult::Refused;
    ready_=false;
    if (!stamp_.matches(observe_recovery(scope,master,stamp_.dependencies)))
      return MultiRecoveryResult::Refused;
    for (const auto &p:live)
      if (p.generation!=stamp_.epoch(p.key.domain)) return MultiRecoveryResult::Refused;
    return stage_.commit(scope,live,fail_after,fail_restore);
  }
  template<typename Inspect> bool inspect_fatal(const Inspect &inspect) const {
    return stage_.inspect_fatal(inspect);
  }
};
}  // namespace blender::bke::multires_journal
