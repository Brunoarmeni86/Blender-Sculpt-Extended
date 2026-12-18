/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_global_frame_snapshot_v02.hh"

namespace blender::bke::multires_global_frame_v02 {
using multires_global_frame_v01::Frame;
using multires_global_frame_v01::GridIdentity;

/* Standalone shadow payload. No evaluator identity or publication authority. */
class FramePayload {
  size_t charge_, grids_, side_;
  std::unique_ptr<GridIdentity[]> identities_;
  std::unique_ptr<Frame[]> frames_;
  FramePayload(size_t charge, size_t grids, size_t side)
      : charge_(charge), grids_(grids), side_(side) {}
 public:
  FramePayload(const FramePayload &) = delete;
  FramePayload &operator=(const FramePayload &) = delete;
  ~FramePayload()
  {
    frames_.reset();
    identities_.reset();
    multires_global_frame_v01::reserved_bytes.fetch_sub(charge_, std::memory_order_relaxed);
  }
  size_t covered() const { return grids_; }
  size_t area() const { return side_ * side_; }
  size_t bytes() const { return charge_; }
  const GridIdentity &identity(size_t g) const { return identities_[g]; }
  const Frame &frame(size_t g, size_t s) const { return frames_[g * area() + s]; }

  /* Inputs must remain stable during capture. Complete coverage only. */
  static std::shared_ptr<const FramePayload> capture(
      size_t grids, size_t side, const GridIdentity *ids, const Frame *frames)
  {
    using namespace multires_global_frame_v01;
    constexpr size_t available = shadow_budget - sizeof(FramePayload);
    if (!ids || !frames || !grids || side < 2 ||
        side > available / sizeof(Frame) / side) {
      return {};
    }
    const size_t area = side * side;
    const size_t per_grid = area * sizeof(Frame) + sizeof(GridIdentity);
    if (grids > available / per_grid) {
      return {};
    }
    const size_t charge = sizeof(FramePayload) + grids * per_grid;
    size_t used = reserved_bytes.load(std::memory_order_relaxed);
    do {
      if (used > shadow_budget - charge) {
        return {};
      }
    } while (!reserved_bytes.compare_exchange_weak(used, used + charge,
                                                    std::memory_order_relaxed));
    std::unique_ptr<FramePayload> result;
    try {
      result.reset(new FramePayload(charge, grids, side));
    }
    catch (...) {
      reserved_bytes.fetch_sub(charge, std::memory_order_relaxed);
      return {};
    }
    try {
      result->identities_ = std::make_unique<GridIdentity[]>(grids);
      result->frames_ = std::make_unique<Frame[]>(grids * area);
      std::copy_n(ids, grids, result->identities_.get());
      std::copy_n(frames, grids * area, result->frames_.get());
      for (size_t i = 0; i < grids * area; ++i) {
        for (float v : result->frames_[i]) {
          if (!std::isfinite(v)) {
            return {};
          }
        }
      }
      return std::shared_ptr<const FramePayload>(std::move(result));
    }
    catch (...) {
      return {};
    }
  }
};
}  // namespace blender::bke::multires_global_frame_v02
