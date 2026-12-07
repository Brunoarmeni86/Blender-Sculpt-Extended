/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>

namespace blender::bke::multires_canonical_publication {

/* F10/F11 standalone shadow protocol. This does not grant native ownership
 * or permit live stores. The native adapter must separately prove all
 * writer coverage, lifetime, destination and derived-queue conditions. */
enum class Phase : uint8_t {
  BeforeMaster, MasterCommitted, ViewPrepared, ViewWriting, Complete,
  RebuildCommittedView, MasterRefused, RecoveryRequired
};
enum class Next : uint8_t {
  None, RetryMasterAllowed, RebuildOnlyFromCommittedMaster, Quarantine
};
struct Scope {
  uint64_t owner = 0, view = 0, master_revision = 0;
  bool valid() const { return owner && view && master_revision && master_revision != UINT64_MAX; }
  bool operator==(const Scope &b) const
  {
    return owner == b.owner && view == b.view && master_revision == b.master_revision;
  }
};
struct PreparedEvidence {
  bool numeric = false, protection = false, derived_queues = false,
       lifetime = false, exclusive = false, destinations = false;
  bool complete() const
  {
    return numeric && protection && derived_queues && lifetime && exclusive && destinations;
  }
};
class Boundary {
  Phase phase_ = Phase::BeforeMaster;
  Scope committed_{};

 public:
  Phase phase() const { return phase_; }
  Next next() const
  {
    switch (phase_) {
      case Phase::MasterRefused: return Next::RetryMasterAllowed;
      case Phase::RebuildCommittedView: return Next::RebuildOnlyFromCommittedMaster;
      case Phase::RecoveryRequired: return Next::Quarantine;
      default: return Next::None;
    }
  }
  bool refuse_master_without_stores()
  {
    if (phase_ != Phase::BeforeMaster) return false;
    phase_ = Phase::MasterRefused;
    return true;
  }
  bool master_committed(const Scope &scope)
  {
    if (phase_ != Phase::BeforeMaster) return false;
    if (!scope.valid()) {
      /* Master stores are already acknowledged; unknown identity is not a
       * reason to replay the stroke or claim a clean rebuild. */
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    committed_ = scope;
    phase_ = Phase::MasterCommitted;
    return true;
  }
  bool prepare_view(const Scope &now, const PreparedEvidence &evidence)
  {
    if (phase_ != Phase::MasterCommitted) return false;
    if (!(committed_ == now)) {
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    if (!evidence.complete()) {
      phase_ = Phase::RebuildCommittedView;
      return false;
    }
    phase_ = Phase::ViewPrepared;
    return true;
  }
  bool begin_view_stores(const Scope &now)
  {
    if (phase_ != Phase::ViewPrepared) return false;
    if (!(committed_ == now)) {
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    phase_ = Phase::ViewWriting;
    return true;
  }
  bool finish_view(const Scope &now, bool exact_readback_and_derived)
  {
    if (phase_ != Phase::ViewWriting) return false;
    if (!(committed_ == now) || !exact_readback_and_derived) {
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    phase_ = Phase::Complete;
    return true;
  }
  bool refuse_view_without_stores(const Scope &now)
  {
    if (phase_ != Phase::MasterCommitted && phase_ != Phase::ViewPrepared) return false;
    if (!(committed_ == now)) {
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    phase_ = Phase::RebuildCommittedView;
    return true;
  }
  bool acknowledge_rebuilt_view(uint64_t owner, uint64_t master_revision,
                                bool verified)
  {
    if (phase_ != Phase::RebuildCommittedView) return false;
    if (!verified || owner != committed_.owner || master_revision != committed_.master_revision) {
      phase_ = Phase::RecoveryRequired;
      return false;
    }
    phase_ = Phase::Complete;
    return true;
  }
};
}  // namespace blender::bke::multires_canonical_publication
