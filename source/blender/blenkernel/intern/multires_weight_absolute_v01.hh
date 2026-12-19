/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include "BLI_array.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_span.hh"

namespace blender::bke::multires_layers::absolute_v01 {

/* Detached experimental reference. No live CCG access or publication authority.
 * Caller must prove current surface identity, complete seam footprint and
 * unchanged composition before use. Never serialize this cache. */
struct Reference {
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
