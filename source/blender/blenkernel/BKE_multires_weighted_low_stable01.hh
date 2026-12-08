/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>
#include <cstring>
#include <limits>
#include <initializer_list>

namespace blender::bke::multires_corrections {

/* A fixed-state post-transform, pre-rounding numerical experiment.
 * This is NOT a tangent-space layer, interpolation rule or publication
 * contract. Weight is the captured effective layer strength only. */
inline bool same_float(float a, float b)
{
  return std::isfinite(a) && std::isfinite(b) &&
         std::memcmp(&a, &b, sizeof(float)) == 0;
}

inline float weighted_low_sum(float limit, float displacement, float low, float weight)
{
  if (low == 0.0f || weight == 0.0f) {
    return limit + displacement;
  }
  return float((double(limit) + double(displacement)) + double(low) * double(weight));
}

inline bool solve_weighted_low(float limit, float displacement, float target,
                               float weight, float &low)
{
  low = 0.0f;
  if (!std::isfinite(limit) || !std::isfinite(displacement) || !std::isfinite(target) ||
      !std::isfinite(weight) || std::abs(weight) < 1e-6f) return false;
  if (same_float(limit + displacement, target)) return true;
  const double ideal = (double(target) - (double(limit) + double(displacement))) /
                       double(weight);
  if (!std::isfinite(ideal) || std::abs(ideal) > std::numeric_limits<float>::max()) return false;
  const float center = float(ideal);
  float lower = center, upper = center;
  for (int i = 0; i <= 4; ++i) {
    for (float v : {lower, upper}) {
      if (std::isfinite(v) && same_float(weighted_low_sum(limit, displacement, v, weight), target)) {
        low = v;
        return true;
      }
    }
    lower = std::nextafter(lower, -std::numeric_limits<float>::infinity());
    upper = std::nextafter(upper, std::numeric_limits<float>::infinity());
  }
  return false;
}

}  // namespace blender::bke::multires_corrections
