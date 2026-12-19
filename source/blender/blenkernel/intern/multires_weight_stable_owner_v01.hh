/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "multires_weight_stable_reference_v01.hh"

namespace blender::bke::multires_layers::stable_reference_v01 {

/* Detached owner, externally serialized. No CCG pointers or publication
 * authority. Budget covers owned arrays and staging, not process peak RAM.
 * External allocations must be charged by the caller under its cache lock. */
class StableOwner {
  absolute_v01::Reference anchor_;
  Array<int> payload_;
  Array<float3> deltas_;
  StableBinding current_;
  int64_t charge_ = 0;
  bool diagnostic_only_ = false;

 public:
  StableOwner() = default;
  StableOwner(const StableOwner &) = delete;
  StableOwner &operator=(const StableOwner &) = delete;

  bool valid() const
  {
    return current_.valid() && anchor_.valid() && charge_ > 0;
  }

  int64_t charge() const { return charge_; }

  /* Exact canonical coverage, without copying retained grid indices.
   * Both input spans must follow the order used by the native capture. */
  bool coverage_matches(const Span<int> footprint, const Span<int> payload) const
  {
    return valid() && footprint.size() == anchor_.grids.size() &&
           payload.size() == payload_.size() &&
           std::equal(footprint.begin(), footprint.end(), anchor_.grids.begin()) &&
           std::equal(payload.begin(), payload.end(), payload_.begin());
  }


  void clear()
  {
    current_ = {};
    anchor_ = {};
    payload_ = {};
    deltas_ = {};
    charge_ = 0;
    diagnostic_only_ = false;
  }

  /* Only admit an empty owner. Capture and delta inputs are borrowed for
   * this call only. Payload order must match the packed unit deltas. */
  bool initialize(const Span<float3> surface,
                  const Span<int> footprint,
                  const Span<int> payload,
                  const Span<float3> deltas,
                  const int area,
                  const StableBinding &binding,
                  const int64_t budget,
                  const int64_t external_charge)
  {
    if (charge_ != 0 || !binding.valid() || area <= 0 ||
        payload.is_empty() || payload.size() > footprint.size() ||
        budget <= 0 || external_charge < 0 || external_charge > budget ||
        footprint.size() > surface.size() / area ||
        payload.size() > deltas.size() / area ||
        deltas.size() != int64_t(payload.size()) * area) {
      return false;
    }
    constexpr int64_t overhead = sizeof(StableOwner) + 512;
    const int64_t available = budget - external_charge;
    const int64_t per_grid = sizeof(int) + int64_t(area) * sizeof(float3);
    if (available < overhead || footprint.size() > (available - overhead) / per_grid) {
      return false;
    }
    const int64_t anchor_charge = footprint.size() * per_grid;
    if (payload.size() > (available - overhead - anchor_charge) / per_grid) {
      return false;
    }
    int previous = -1;
    for (const int grid : payload) {
      if (grid <= previous) {
        return false;
      }
      previous = grid;
    }
    for (const float3 &d : deltas) {
      if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.z)) {
        return false;
      }
    }
    try {
      absolute_v01::Reference anchor;
      if (!absolute_v01::capture(surface, footprint, area, binding.effective_weight,
                                binding.observed, available, anchor)) {
        return false;
      }
      for (const int grid : payload) {
        if (!std::binary_search(anchor.grids.begin(), anchor.grids.end(), grid)) {
          return false;
        }
      }
      Array<int> owned_payload(payload);
      Array<float3> owned_deltas(deltas);
      anchor_ = std::move(anchor);
      payload_ = std::move(owned_payload);
      deltas_ = std::move(owned_deltas);
      current_ = binding;
      charge_ = overhead + anchor_charge + payload.size() * per_grid;
      return true;
    }
    catch (const std::bad_alloc &) {
      clear();
      return false;
    }
  }

  bool accept(const TransitionReceipt &receipt)
  {
    if (diagnostic_only_ || !valid() || !advance(current_, receipt)) {
      clear();
      return false;
    }
    return true;
  }

  bool accept_shadow(const ShadowTransitionReceipt &receipt)
  {
    if (!valid() || !shadow_transition_valid(current_, receipt)) {
      clear();
      return false;
    }
    current_ = receipt.observed.after;
    diagnostic_only_ = true;
    return true;
  }

  /* Output must be empty so its previous allocation cannot escape accounting.
   * Candidate is evaluated from the original anchor, never the last output.
   * Caller must prove live identity independently before requesting a result. */
  bool compose(const StableBinding &live,
               const float next_weight,
               const int64_t budget,
               const int64_t external_charge,
               Array<float3> &output) const
  {
    if (!valid() || !current_.matches(live) || !output.is_empty() ||
        budget <= 0 || external_charge < 0 || external_charge > budget ||
        charge_ > budget - external_charge) {
      return false;
    }
    return absolute_v01::compose_region(anchor_, payload_.as_span(), deltas_.as_span(),
                                         next_weight, budget - external_charge - charge_,
                                         output);
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
