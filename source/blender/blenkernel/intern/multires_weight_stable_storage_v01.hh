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
  StableBinding current_;
  bool active_ = false;
  bool diagnostic_only_ = false;
  bool exhausted_ = false;

 public:
  void revoke()
  {
    active_ = false;
    diagnostic_only_ = false;
    current_ = {};
    serial_ = 0;
  }

  bool begin(const Binding &observed, const float weight, const bool storage_verified)
  {
    revoke();
    if (exhausted_ || !storage_verified || !observed.valid() || !std::isfinite(weight)) {
      return false;
    }
    if (epoch_ == std::numeric_limits<uint64_t>::max()) {
      exhausted_ = true;
      return false;
    }
    ++epoch_;
    serial_ = 1;
    current_ = {observed, epoch_, serial_, weight};
    active_ = true;
    return true;
  }

  StableBinding snapshot(const Binding &observed, const float weight) const
  {
    if (!active_ || !observed.valid() ||
        !current_.observed.matches(observed) || weight != current_.effective_weight) {
      return {};
    }
    return current_;
  }

  bool complete_shadow(const StableBinding &before, const Binding &after,
                       const float weight, const TransitionKind kind,
                       const bool observations_matched, ShadowTransitionReceipt &destination)
  {
    destination = {};
    if (!active_ || serial_ == std::numeric_limits<uint64_t>::max() ||
        !current_.matches(before)) {
      revoke();
      return false;
    }
    ShadowTransitionReceipt candidate;
    candidate.observed.before = before;
    candidate.observed.after = {after, epoch_, serial_ + 1, weight};
    candidate.observed.kind = kind;
    candidate.observed.native_completed = observations_matched;
    candidate.observed.lifetime_verified = observations_matched;
    candidate.observed.footprint_verified = observations_matched;
    candidate.observations_matched = observations_matched;
    if (!shadow_transition_valid(current_, candidate)) {
      revoke();
      return false;
    }
    ++serial_;
    current_ = candidate.observed.after;
    diagnostic_only_ = true;
    destination = candidate;
    return true;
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
    if (diagnostic_only_ || !active_ || serial_ == std::numeric_limits<uint64_t>::max() ||
        !current_.matches(before)) {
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
    current_ = candidate.after;
    destination = candidate;
    return true;
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
