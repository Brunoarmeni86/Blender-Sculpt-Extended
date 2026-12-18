/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_global_frame_cache_v01.hh"
#include <cmath>
#include <cstring>

namespace blender::bke::multires_global_frame_v02 {

/* Diagnostic only. Owns packed XYZ floats, not evaluator or Mesh pointers.
 * The caller must stage before refine and publish only after success.
 * Shares V01's nominal payload allowance (not a total RSS bound). */
class CageSnapshot {
  size_t charge_;
  size_t count_;
  std::unique_ptr<float[]> xyz_;
  CageSnapshot(size_t charge, size_t count) : charge_(charge), count_(count) {}

 public:
  CageSnapshot(const CageSnapshot &) = delete;
  CageSnapshot &operator=(const CageSnapshot &) = delete;
  ~CageSnapshot()
  {
    xyz_.reset();
    multires_global_frame_v01::reserved_bytes.fetch_sub(charge_, std::memory_order_relaxed);
  }
  size_t bytes() const { return charge_; }
  size_t vertices() const { return count_ / 3; }
  bool exact_match(const CageSnapshot &other) const
  {
    return count_ == other.count_ &&
           std::memcmp(xyz_.get(), other.xyz_.get(), count_ * sizeof(float)) == 0;
  }
  static std::unique_ptr<const CageSnapshot> capture(const float *xyz, size_t vertices)
  {
    using namespace multires_global_frame_v01;
    if (!xyz || !vertices || vertices > (shadow_budget - sizeof(CageSnapshot)) / sizeof(float) / 3) {
      return {};
    }
    const size_t count = vertices * 3;
    const size_t charge = sizeof(CageSnapshot) + count * sizeof(float);
    size_t used = reserved_bytes.load(std::memory_order_relaxed);
    do {
      if (used > shadow_budget - charge) {
        return {};
      }
    } while (!reserved_bytes.compare_exchange_weak(used, used + charge, std::memory_order_relaxed));
    std::unique_ptr<CageSnapshot> result;
    try {
      result.reset(new CageSnapshot(charge, count));
    }
    catch (...) {
      reserved_bytes.fetch_sub(charge, std::memory_order_relaxed);
      return {};
    }
    try {
      result->xyz_ = std::make_unique<float[]>(count);
      std::memcpy(result->xyz_.get(), xyz, count * sizeof(float));
      for (size_t i = 0; i < count; ++i) {
        if (!std::isfinite(result->xyz_[i])) {
          return {};
        }
      }
    }
    catch (...) {
      return {};
    }
    return result;
  }
};

}  // namespace blender::bke::multires_global_frame_v02
