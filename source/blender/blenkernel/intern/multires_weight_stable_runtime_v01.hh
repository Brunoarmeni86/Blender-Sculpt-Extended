/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "multires_weight_stable_owner_v01.hh"
#include <mutex>

namespace blender::bke::multires_layers::stable_reference_v01 {

/* Experimental single-slot registry. No borrowed native pointers.
 * The mutex serializes registry operations, NOT native geometry writers.
 * Native lifetime and exclusive writer proofs remain mandatory.
 * No global instance or production call sites are installed here. */
class ShadowRuntime {
  std::mutex mutex_;
  StableOwner owner_;
  StableBinding current_;
  bool pending_ = false;
  float requested_weight_ = 0.0f;
  TransitionKind requested_kind_ = TransitionKind::Unknown;

  void revoke_locked()
  {
    owner_.clear();
    current_ = {};
    pending_ = false;
    requested_weight_ = 0.0f;
    requested_kind_ = TransitionKind::Unknown;
  }

 public:
  bool capture(const Span<float3> surface,
               const Span<int> footprint,
               const Span<int> payload,
               const Span<float3> deltas,
               const int area,
               const StableBinding &binding,
               const int64_t budget,
               const int64_t external_charge)
  {
    std::lock_guard lock(mutex_);
    revoke_locked();
    if (!owner_.initialize(surface, footprint, payload, deltas, area,
                           binding, budget, external_charge)) {
      return false;
    }
    current_ = binding;
    return true;
  }

  /* Detached preparation; no native publication or binding advancement. */
  bool prepare(const StableBinding &live,
               const float next_weight,
               const TransitionKind kind,
               const int64_t budget,
               const int64_t external_charge,
               Array<float3> &output)
  {
    std::lock_guard lock(mutex_);
    if (pending_ || !current_.matches(live) || !std::isfinite(next_weight) ||
        (kind != TransitionKind::Strength && kind != TransitionKind::Visibility) ||
        !owner_.compose(live, next_weight, budget, external_charge, output)) {
      revoke_locked();
      return false;
    }
    pending_ = true;
    requested_weight_ = next_weight;
    requested_kind_ = kind;
    return true;
  }

  /* Requires independently verified native completion. */
  bool complete(const TransitionReceipt &receipt)
  {
    std::lock_guard lock(mutex_);
    if (!pending_ || receipt.kind != requested_kind_ ||
        receipt.after.effective_weight != requested_weight_ ||
        !transition_valid(current_, receipt) || !owner_.accept(receipt)) {
      revoke_locked();
      return false;
    }
    current_ = receipt.after;
    pending_ = false;
    requested_weight_ = 0.0f;
    requested_kind_ = TransitionKind::Unknown;
    return true;
  }

  void abort()
  {
    std::lock_guard lock(mutex_);
    revoke_locked();
  }

  void invalidate()
  {
    abort();
  }

  bool has_pending()
  {
    std::lock_guard lock(mutex_);
    return pending_;
  }

  int64_t retained_charge()
  {
    std::lock_guard lock(mutex_);
    return owner_.charge();
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
