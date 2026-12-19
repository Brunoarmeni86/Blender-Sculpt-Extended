/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>
#include <cstdint>
#include <limits>
#include "BLI_array.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_span.hh"

namespace blender::bke::multires_layers::absolute_v01 {

/* Detached experimental reference. No live CCG access or publication authority.
 * Caller must prove current surface identity, complete seam footprint and
 * unchanged composition before use. Never serialize this cache. */
/* Caller-supplied identity receipt. Epochs must come from audited native
 * writers, not from pointer identity or a diagnostic hash alone.
 * Zero means unavailable: refuse reuse. */
struct Binding {
  uint64_t view_generation = 0;
  uint64_t composition_epoch = 0;
  uint64_t surface_epoch = 0;
  uint64_t layer_uid = 0;
  int level = 0;

  bool valid() const
  {
    return view_generation != 0 && composition_epoch != 0 &&
           surface_epoch != 0 && layer_uid != 0 && level > 0 && level <= 13;
  }

  bool matches(const Binding &other) const
  {
    return valid() && other.valid() &&
           view_generation == other.view_generation &&
           composition_epoch == other.composition_epoch &&
           surface_epoch == other.surface_epoch &&
           layer_uid == other.layer_uid && level == other.level;
  }
};

struct Reference {
  Binding binding;
  Array<int> grids;
  Array<float3> positions;
  float weight = 0.0f;
  int area = 0;

  bool valid() const
  {
    return area > 0 && !grids.is_empty() && std::isfinite(weight) &&
           positions.size() == int64_t(grids.size()) * area;
  }
};

/* Read-only admission. No epoch advancement or publication authority.
 * Footprint must be canonical (sorted, unique), as stored by capture. */
inline bool reusable(const Reference &reference,
                     const Binding &current,
                     const Span<int> footprint,
                     const int area)
{
  if (!reference.valid() || !reference.binding.matches(current) ||
      reference.area != area || reference.grids.size() != footprint.size()) {
    return false;
  }
  for (const int64_t i : footprint.index_range()) {
    if (reference.grids[i] != footprint[i]) {
      return false;
    }
  }
  return true;
}

/* Charge only owned arrays plus conservative metadata; not process peak RAM.
 * Reject before allocation. */
inline bool fits(const int64_t grids, const int area, const int64_t budget)
{
  constexpr int64_t overhead = sizeof(Reference) + 128;
  if (grids <= 0 || area <= 0 || budget <= overhead) {
    return false;
  }
  const int64_t per_grid = sizeof(int) + int64_t(area) * sizeof(float3);
  return grids <= (budget - overhead) / per_grid;
}

/* Capture a sorted, unique, caller-validated footprint into detached storage.
 * No live surface writes. Failure leaves the previous reference untouched.
 * Budget covers the candidate alone; caller must account for any retained
 * reference and other cache allocations separately. */
inline bool capture(const Span<float3> surface,
                    const Span<int> footprint,
                    const int area,
                    const float weight,
                    const Binding &binding,
                    const int64_t budget,
                    Reference &destination)
{
  if (!binding.valid() || !std::isfinite(weight) || !fits(footprint.size(), area, budget) ||
      surface.size() % area != 0 ||
      footprint.size() > surface.size() / area) {
    return false;
  }
  try {
    Reference candidate;
    candidate.binding = binding;
    candidate.area = area;
    candidate.weight = weight;
    candidate.grids = Array<int>(footprint);
    std::sort(candidate.grids.begin(), candidate.grids.end());
    int previous = -1;
    for (const int grid : candidate.grids) {
      if (grid <= previous || grid >= surface.size() / area) {
        return false;
      }
      previous = grid;
    }
    candidate.positions = Array<float3>(int64_t(footprint.size()) * area);
    for (const int64_t j : candidate.grids.index_range()) {
      const auto src = surface.slice(int64_t(candidate.grids[j]) * area, area);
      auto dst = candidate.positions.as_mutable_span().slice(j * area, area);
      for (int i = 0; i < area; i++) {
        const float3 &p = src[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
          return false;
        }
        dst[i] = p;
      }
    }
    destination = std::move(candidate);
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
}

/* Pure arithmetic candidate. Input reference must never be updated from the
 * previous output. This does not certify native evaluator equivalence. */
inline bool compose_sample(const float3 &reference,
                           const float3 &unit_delta,
                           const float reference_weight,
                           const float new_weight,
                           float3 &result)
{
  if (!std::isfinite(reference_weight) || !std::isfinite(new_weight)) {
    return false;
  }
  float3 candidate;
  for (int axis = 0; axis < 3; axis++) {
    const double r = reference[axis];
    const double d = unit_delta[axis];
    const double value = r + d * (double(new_weight) - double(reference_weight));
    if (!std::isfinite(r) || !std::isfinite(d) || !std::isfinite(value) ||
        std::abs(value) > std::numeric_limits<float>::max()) {
      return false;
    }
    candidate[axis] = float(value);
  }
  result = candidate;
  return true;
}

}  // namespace blender::bke::multires_layers::absolute_v01
