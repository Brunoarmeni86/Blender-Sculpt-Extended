/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "multires_weight_stable_reference_v01.hh"

namespace blender::bke::multires_layers::stable_reference_v01 {

/* Experimental storage receipt, not a native lifetime lease.
 * All calls require external serialization. A new epoch is admitted only
 * after independent verification of the native storage and writer boundary.
 * Never derive storage identity from a CCG address or scalar payload epoch. */
class StorageIdentity {
  uint64_t epoch_ = 0;
  uint64_t serial_ = 0;
  uint64_t generation_ = 0;
  bool active_ = false;
  bool exhausted_ = false;

 public:
  void revoke()
  {
    active_ = false;
    generation_ = 0;
    serial_ = 0;
  }

  bool begin(const Binding &observed, const bool storage_verified)
  {
    revoke();
    if (exhausted_ || !storage_verified || !observed.valid()) {
      return false;
    }
    if (epoch_ == std::numeric_limits<uint64_t>::max()) {
      exhausted_ = true;
      return false;
    }
    ++epoch_;
    serial_ = 1;
    generation_ = observed.view_generation;
    active_ = true;
    return true;
  }

  StableBinding snapshot(const Binding &observed, const float weight) const
  {
    if (!active_ || !observed.valid() ||
        observed.view_generation != generation_ || !std::isfinite(weight)) {
      return {};
    }
    return {observed, epoch_, serial_, weight};
  }

  /* Verification flags are supplied by the audited native transaction,
   * never synthesized here. Failed or replayed transitions revoke admission. */
  bool complete(const StableBinding &before,
                const Binding &after,
                const float weight,
                const TransitionKind kind,
                const bool exclusive_scalar_verified,
                const bool native_completed,
                const bool lifetime_verified,
                const bool footprint_verified,
                TransitionReceipt &destination)
  {
    destination = {};
    if (!active_ || serial_ == std::numeric_limits<uint64_t>::max() ||
        !snapshot(before.observed, before.effective_weight).matches(before)) {
      revoke();
      return false;
    }
    TransitionReceipt candidate;
    candidate.before = before;
    candidate.after = {after, epoch_, serial_ + 1, weight};
    candidate.kind = kind;
    candidate.exclusive_scalar_verified = exclusive_scalar_verified;
    candidate.native_completed = native_completed;
    candidate.lifetime_verified = lifetime_verified;
    candidate.footprint_verified = footprint_verified;
    if (!transition_valid(before, candidate)) {
      revoke();
      return false;
    }
    ++serial_;
    destination = candidate;
    return true;
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
