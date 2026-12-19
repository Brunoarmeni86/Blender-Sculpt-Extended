/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "multires_weight_stable_owner_v01.hh"
#include "multires_weight_stable_storage_v01.hh"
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

  bool complete_shadow(const ShadowTransitionReceipt &receipt)
  {
    std::lock_guard lock(mutex_);
    if (!pending_ || receipt.observed.kind != requested_kind_ ||
        receipt.observed.after.effective_weight != requested_weight_ ||
        !shadow_transition_valid(current_, receipt) || !owner_.accept_shadow(receipt)) {
      revoke_locked();
      return false;
    }
    current_ = receipt.observed.after;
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

  /* Read-only coverage check under the same registry lock as prepare. */
  bool coverage_matches(const Span<int> footprint, const Span<int> payload)
  {
    std::lock_guard lock(mutex_);
    return owner_.coverage_matches(footprint, payload);
  }

  int64_t retained_charge()
  {
    std::lock_guard lock(mutex_);
    return owner_.charge();
  }
};

/* Single externally serialized transaction owner. Proofs must come from
 * native callers; diagnostic continuity alone never admits storage. */
class TransactionCoordinator {
  StorageIdentity storage_;
  ShadowRuntime runtime_;
  StableBinding pending_;

 public:
  void revoke()
  {
    runtime_.abort();
    storage_.revoke();
    pending_ = {};
  }

  bool capture(const Binding &observed, const float weight, const bool storage_verified,
               Span<float3> surface, Span<int> footprint, Span<int> payload,
               Span<float3> deltas, const int area, const int64_t budget,
               const int64_t external_charge)
  {
    revoke();
    if (!storage_.begin(observed, weight, storage_verified) ||
        !runtime_.capture(surface, footprint, payload, deltas, area,
                          storage_.snapshot(observed, weight), budget, external_charge)) {
      revoke();
      return false;
    }
    return true;
  }

  bool prepare(const Binding &observed, const float weight, const float next_weight,
               const TransitionKind kind, const int64_t budget,
               const int64_t external_charge, Array<float3> &output)
  {
    if (pending_.valid()) {
      revoke();
      return false;
    }
    pending_ = storage_.snapshot(observed, weight);
    if (!pending_.valid() ||
        !runtime_.prepare(pending_, next_weight, kind, budget, external_charge, output)) {
      revoke();
      return false;
    }
    return true;
  }

  /* Caller serializes native access. A coverage mismatch retires the
   * reference and any pending candidate; it never grants publication. */
  bool verify_coverage(const Span<int> footprint, const Span<int> payload)
  {
    if (!runtime_.coverage_matches(footprint, payload)) {
      revoke();
      return false;
    }
    return true;
  }

  bool complete_shadow(const Binding &after, const float weight, const TransitionKind kind,
                       const bool observations_matched)
  {
    ShadowTransitionReceipt receipt;
    if (!pending_.valid() ||
        !storage_.complete_shadow(pending_, after, weight, kind, observations_matched, receipt) ||
        !runtime_.complete_shadow(receipt)) {
      revoke();
      return false;
    }
    pending_ = {};
    return true;
  }

  bool complete(const Binding &after, const float weight, const TransitionKind kind,
                const bool exclusive_scalar_verified, const bool native_completed,
                const bool lifetime_verified, const bool footprint_verified)
  {
    TransitionReceipt receipt;
    if (!pending_.valid() ||
        !storage_.complete(pending_, after, weight, kind, exclusive_scalar_verified,
                           native_completed, lifetime_verified, footprint_verified, receipt) ||
        !runtime_.complete(receipt)) {
      revoke();
      return false;
    }
    pending_ = {};
    return true;
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
