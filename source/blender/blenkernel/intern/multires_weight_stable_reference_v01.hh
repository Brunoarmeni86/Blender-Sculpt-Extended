/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "multires_weight_absolute_v01.hh"

namespace blender::bke::multires_layers::stable_reference_v01 {

using absolute_v01::Binding;

/* Experimental receipt model only. No native writer coverage or authority.
 * The caller must independently prove serialized lifetime and exclusive
 * scalar transition. Never infer those proofs from epoch differences. */
struct StableBinding {
  Binding observed;
  uint64_t storage_epoch = 0;
  uint64_t transaction_serial = 0;
  float effective_weight = 0.0f;

  bool valid() const
  {
    return observed.valid() && storage_epoch != 0 &&
           transaction_serial != 0 && std::isfinite(effective_weight);
  }

  bool matches(const StableBinding &other) const
  {
    return valid() && other.valid() && observed.matches(other.observed) &&
           storage_epoch == other.storage_epoch &&
           transaction_serial == other.transaction_serial &&
           effective_weight == other.effective_weight;
  }
};

enum class TransitionKind { Unknown, Strength, Visibility };

struct TransitionReceipt {
  StableBinding before;
  StableBinding after;
  TransitionKind kind = TransitionKind::Unknown;
  bool exclusive_scalar_verified = false;
  bool native_completed = false;
  bool lifetime_verified = false;
  bool footprint_verified = false;
};

/* Pure validator, not a proof producer. All verification flags default to
 * false. No assumption about the number of surface epoch increments. */
inline bool transition_observations_valid(const StableBinding &current,
                                          const TransitionReceipt &receipt)
{
  const auto &a = receipt.before;
  const auto &b = receipt.after;
  if (!current.matches(a) || !b.valid() ||
      !receipt.native_completed ||
      !receipt.lifetime_verified || !receipt.footprint_verified ||
      (receipt.kind != TransitionKind::Strength &&
       receipt.kind != TransitionKind::Visibility)) {
    return false;
  }
  return a.transaction_serial != std::numeric_limits<uint64_t>::max() &&
         b.transaction_serial == a.transaction_serial + 1 &&
         a.storage_epoch == b.storage_epoch &&
         a.observed.view_generation == b.observed.view_generation &&
         a.observed.layer_uid == b.observed.layer_uid &&
         a.observed.level == b.observed.level &&
         b.observed.surface_epoch >= a.observed.surface_epoch &&
         b.observed.composition_epoch >= a.observed.composition_epoch &&
         b.observed.payload_epoch >= a.observed.payload_epoch &&
         (a.effective_weight == b.effective_weight ||
          b.observed.surface_epoch > a.observed.surface_epoch);
}

/* Strict completion retains its original exclusivity requirement. */
inline bool transition_valid(const StableBinding &current,
                             const TransitionReceipt &receipt)
{
  return receipt.exclusive_scalar_verified && transition_observations_valid(current, receipt);
}

/* Distinct diagnostic receipt: never convertible to an exclusive proof. */
struct ShadowTransitionReceipt {
  TransitionReceipt observed;
  bool observations_matched = false;
};

inline bool shadow_transition_valid(const StableBinding &current,
                                    const ShadowTransitionReceipt &receipt)
{
  return receipt.observations_matched && !receipt.observed.exclusive_scalar_verified &&
         transition_observations_valid(current, receipt.observed);
}

/* Advance only the observation receipt. The geometric anchor is deliberately
 * absent from this API. Failure revokes admission instead of retaining a
 * potentially stale receipt. */
inline bool advance(StableBinding &current, const TransitionReceipt &receipt)
{
  if (!transition_valid(current, receipt)) {
    current = {};
    return false;
  }
  current = receipt.after;
  return true;
}

}  // namespace blender::bke::multires_layers::stable_reference_v01
