/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_global_frame_payload_v02.hh"

namespace blender::bke::multires_global_frame_v02 {

/* Explicit settings, never compare struct padding. The topology stream must
 * encode the complete effective converter input, including crease data.
 * Until that producer is audited this class has no operational authority. */
struct TopologySettings {
  bool simple, adaptive, creases;
  int isolation, boundary, fvar;
  bool operator==(const TopologySettings &b) const
  {
    return simple == b.simple && adaptive == b.adaptive && creases == b.creases &&
           isolation == b.isolation && boundary == b.boundary && fvar == b.fvar;
  }
};

class GeometryIdentity {
  TopologySettings settings_;
  size_t charge_, count_;
  std::unique_ptr<uint32_t[]> words_;
  GeometryIdentity(TopologySettings settings, size_t charge, size_t count)
      : settings_(settings), charge_(charge), count_(count) {}
 public:
  GeometryIdentity(const GeometryIdentity &) = delete;
  GeometryIdentity &operator=(const GeometryIdentity &) = delete;
  ~GeometryIdentity()
  {
    words_.reset();
    multires_global_frame_v01::reserved_bytes.fetch_sub(charge_, std::memory_order_relaxed);
  }
  bool exact_match(const GeometryIdentity &b) const
  {
    return settings_ == b.settings_ && count_ == b.count_ &&
           std::memcmp(words_.get(), b.words_.get(), count_ * sizeof(uint32_t)) == 0;
  }
  static std::unique_ptr<const GeometryIdentity> capture(
      TopologySettings settings, const uint32_t *words, size_t count)
  {
    using namespace multires_global_frame_v01;
    if (!words || !count || count > (shadow_budget - sizeof(GeometryIdentity)) / sizeof(uint32_t)) {
      return {};
    }
    const size_t charge = sizeof(GeometryIdentity) + count * sizeof(uint32_t);
    size_t used = reserved_bytes.load(std::memory_order_relaxed);
    do {
      if (used > shadow_budget - charge) {
        return {};
      }
    } while (!reserved_bytes.compare_exchange_weak(used, used + charge, std::memory_order_relaxed));
    std::unique_ptr<GeometryIdentity> result;
    try {
      result.reset(new GeometryIdentity(settings, charge, count));
    }
    catch (...) {
      reserved_bytes.fetch_sub(charge, std::memory_order_relaxed);
      return {};
    }
    try {
      result->words_ = std::make_unique<uint32_t[]>(count);
      std::copy_n(words, count, result->words_.get());
      return result;
    }
    catch (...) {
      return {};
    }
  }
};
}  // namespace blender::bke::multires_global_frame_v02
