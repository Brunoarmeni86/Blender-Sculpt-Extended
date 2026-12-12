/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_layer_residual_stable01.hh"

namespace blender::bke::multires_layer_residual {

/* Detached, conservative correction-relevant footprint for a topological
 * symmetry transfer. Never infer correction values from High or mirror Low
 * bits directly: the native weighted evaluator determines their response.
 * This only identifies which keys need an independent numeric decision. */
struct SymmetryCorrectionPlan {
  std::vector<ResidualKey> keys;
  size_t axis_count = 0;
  size_t low_count = 0;
};

/* mirror_corner resolves persistent corner identity, not a grid array index.
 * resolve verifies the actual prior High bits for both domains. The caller
 * still owns full surface closure, mask/visibility and publication authority. */
template<typename Mirror, typename Resolve>
bool plan_symmetry_corrections(const CorrectionState &prior,
                               const int uid,
                               const int level,
                               Mirror mirror_corner,
                               Resolve resolve,
                               SymmetryCorrectionPlan &out)
{
  if (uid <= 0 || level < 1 || level > 13) return false;
  const uint32_t side = (uint32_t(1) << (level - 1)) + 1;
  const uint32_t area = side * side;
  try {
    if ((!prior.axis.empty() && !validate_axis_records(prior.axis, uid, level, area, resolve)) ||
        (!prior.low.empty() && !validate_records(prior.low, uid, level, area, resolve)))
      return false;
    SymmetryCorrectionPlan candidate;
    candidate.axis_count = prior.axis.size();
    candidate.low_count = prior.low.size();
    candidate.keys.reserve(2 * (candidate.axis_count + candidate.low_count));
    auto add = [&](const ResidualKey &key) {
      const int other = mirror_corner(key.first);
      if (other <= 0 || mirror_corner(other) != key.first) return false;
      const uint32_t transpose = (key.second % side) * side + key.second / side;
      candidate.keys.push_back(key);
      candidate.keys.emplace_back(other, transpose);
      return true;
    };
    for (const auto &row : prior.axis) if (!add(axis_key(row))) return false;
    for (const auto &row : prior.low) if (!add(record_key(row))) return false;
    std::sort(candidate.keys.begin(), candidate.keys.end());
    candidate.keys.erase(std::unique(candidate.keys.begin(), candidate.keys.end()),
                         candidate.keys.end());
    out.keys.swap(candidate.keys);
    out.axis_count = candidate.axis_count;
    out.low_count = candidate.low_count;
    return true;
  }
  catch (...) {
    return false;
  }
}

}  // namespace blender::bke::multires_layer_residual
