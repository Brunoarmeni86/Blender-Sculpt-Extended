/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_global_frame_identity_v02.hh"

namespace blender::bke::multires_global_frame_v02 {
/* Immutable layout is represented by the payload's ordered grid identities.
 * Total grid count distinguishes a bounded prefix from a complete surface. */
class FrameBinding {
  std::shared_ptr<const GeometryIdentity> geometry_;
  std::shared_ptr<const CageSnapshot> cage_;
  std::shared_ptr<const multires_global_frame_v01::Cache> payload_;
  int level_;
  size_t side_, total_;
  FrameBinding(std::shared_ptr<const GeometryIdentity> geometry,
               std::shared_ptr<const CageSnapshot> cage,
               std::shared_ptr<const multires_global_frame_v01::Cache> payload,
               int level, size_t side, size_t total)
      : geometry_(std::move(geometry)), cage_(std::move(cage)),
        payload_(std::move(payload)), level_(level), side_(side), total_(total) {}
 public:
  FrameBinding(const FrameBinding &) = delete;
  FrameBinding &operator=(const FrameBinding &) = delete;
  static std::unique_ptr<const FrameBinding> create(
      std::shared_ptr<const GeometryIdentity> geometry,
      std::shared_ptr<const CageSnapshot> cage,
      std::shared_ptr<const multires_global_frame_v01::Cache> payload,
      int level, size_t side, size_t total)
  {
    if (!geometry || !cage || !payload || level < 1 || level > 13 ||
        side != (size_t(1) << (level - 1)) + 1 ||
        payload->key.level != level || payload->key.side != int(side) ||
        payload->area() != side * side || !total || payload->covered > total) {
      return {};
    }
    for (size_t i = 0; i < payload->covered; ++i) {
      const auto &id = payload->identity(i);
      if (id.ptex < 0 || id.corner < 0 || id.vertex < 0) { return {}; }
    }
    try {
      return std::unique_ptr<const FrameBinding>(new FrameBinding(
          std::move(geometry), std::move(cage), std::move(payload), level, side, total));
    }
    catch (...) { return {}; }
  }
  bool matches(const GeometryIdentity &geometry, const CageSnapshot &cage,
               int level, size_t side, size_t total,
               const GridIdentity *ids, size_t covered) const
  {
    if (!ids || level != level_ || side != side_ || total != total_ ||
        covered != payload_->covered || !geometry_->exact_match(geometry) ||
        !cage_->exact_match(cage)) { return false; }
    for (size_t i = 0; i < covered; ++i) {
      if (!(payload_->identity(i) == ids[i])) { return false; }
    }
    return true;
  }
  bool matches_inputs(const GeometryIdentity &geometry, const CageSnapshot &cage,
                      const multires_global_frame_v01::Cache &cache) const
  {
    return payload_.get() == &cache && geometry_->exact_match(geometry) &&
           cage_->exact_match(cage);
  }
  /* Diagnostic comparison only: never supplies frames to native arithmetic. */
  bool compare_frame(size_t grid, size_t sample, const Frame &native) const
  {
    return grid < payload_->covered && sample < payload_->area() &&
           std::memcmp(payload_->frame(grid, sample).data(), native.data(),
                       native.size() * sizeof(float)) == 0;
  }
};
}  // namespace blender::bke::multires_global_frame_v02
