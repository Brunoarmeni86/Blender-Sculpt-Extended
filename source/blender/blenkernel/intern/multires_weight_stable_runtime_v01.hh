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
    owner_.clear();
    current_ = {};
    if (!owner_.initialize(surface, footprint, payload, deltas, area,
                           binding, budget, external_charge)) {
      return false;
    }
    current_ = binding;
    return true;
  }

  void invalidate()
  {
    std::lock_guard lock(mutex_);
    owner_.clear();
    current_ = {};
  }

  /* Called only after independently verified native completion.
   * Output is detached and never published to CCG by this registry.
   * Any rejected receipt or failed staging revokes the entire slot. */
  bool observe(const TransitionReceipt &receipt,
               const int64_t budget,
               const int64_t external_charge,
               Array<float3> &output)
  {
    std::lock_guard lock(mutex_);
    if (!transition_valid(current_, receipt) ||
        !owner_.compose(current_, receipt.after.effective_weight,
                        budget, external_charge, output) ||
        !owner_.accept(receipt)) {
      owner_.clear();
      current_ = {};
      return false;
    }
    current_ = receipt.after;
    return true;
  }

  int64_t retained_charge()
  {
    std::lock_guard lock(mutex_);
    return owner_.charge();
  }
};

}  // namespace blender::bke::multires_layers::stable_reference_v01
