/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>
#include <utility>
#include <cstdint>
#include <limits>
#include "BLI_array.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_span.hh"
#include "BLI_task.hh"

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
  uint64_t payload_epoch = 0;
  uint64_t layer_uid = 0;
  int level = 0;

  bool valid() const
  {
    return view_generation != 0 && composition_epoch != 0 &&
           surface_epoch != 0 && payload_epoch != 0 && layer_uid != 0 && level > 0 && level <= 13;
  }

  bool matches(const Binding &other) const
  {
    return valid() && other.valid() &&
           view_generation == other.view_generation &&
           composition_epoch == other.composition_epoch &&
           surface_epoch == other.surface_epoch &&
           payload_epoch == other.payload_epoch &&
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

/* Combined incremental budget: existing cache charge, retained reference,
 * new reference and detached output coexist until successful publication.
 * Caller supplies actual retained charges under the cache lock. No claim
 * about allocator overhead or total process peak memory. */
inline bool transaction_fits(const int64_t budget,
                             const int64_t cache_charge,
                             const int64_t retained_charge,
                             const int64_t grids,
                             const int area)
{
  if (budget <= 0 || cache_charge < 0 || retained_charge < 0 ||
      cache_charge > budget || retained_charge > budget - cache_charge ||
      grids <= 0 || area <= 0) {
    return false;
  }
  constexpr int64_t overhead = sizeof(Reference) + 256;
  const int64_t remaining = budget - cache_charge - retained_charge;
  const int64_t per_grid = sizeof(int) + int64_t(area) * 2 * sizeof(float3);
  return remaining >= overhead && grids <= (remaining - overhead) / per_grid;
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

/* Stage all footprint coordinates, including seam-only grids. Unit deltas
 * are packed in sorted payload order. No live writes, even on failure.
 * Caller owns serialization and validates binding and footprint first.
 * Budget is additional staging storage, not total retained memory. */
inline bool compose_region(const Reference &reference,
                           const Span<int> payload_grids,
                           const Span<float3> unit_deltas,
                           const float new_weight,
                           const int64_t budget,
                           Array<float3> &destination)
{
  if (!reference.valid() || !reference.binding.valid() ||
      !std::isfinite(new_weight) || payload_grids.is_empty() ||
      payload_grids.size() > reference.grids.size() ||
      unit_deltas.size() != int64_t(payload_grids.size()) * reference.area ||
      budget < 128 ||
      reference.positions.size() > (budget - 128) / int64_t(sizeof(float3))) {
    return false;
  }
  int previous = -1;
  for (const int grid : payload_grids) {
    if (grid <= previous ||
        !std::binary_search(reference.grids.begin(), reference.grids.end(), grid)) {
      return false;
    }
    previous = grid;
  }
  try {
    Array<float3> candidate(reference.positions.as_span());
    std::atomic<bool> valid{true};
    threading::parallel_for(payload_grids.index_range(), 1, [&](const IndexRange range) {
      for (const int64_t j : range) {
        const auto it = std::lower_bound(reference.grids.begin(),
                                         reference.grids.end(),
                                         payload_grids[j]);
        const int64_t offset = int64_t(it - reference.grids.begin()) * reference.area;
        for (int i = 0; i < reference.area; i++) {
          if (!compose_sample(reference.positions[offset + i],
                              unit_deltas[j * reference.area + i],
                              reference.weight,
                              new_weight,
                              candidate[offset + i])) {
            valid.store(false, std::memory_order_relaxed);
            break;
          }
        }
      }
    });
    if (!valid.load(std::memory_order_relaxed)) {
      return false;
    }
    destination = std::move(candidate);
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
}

}  // namespace blender::bke::multires_layers::absolute_v01
