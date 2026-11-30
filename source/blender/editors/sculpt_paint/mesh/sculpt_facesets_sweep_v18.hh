/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cmath>

namespace blender::ed::sculpt_paint::facesets_sweep_v18 {

/* Finite-length current-radius capsule; not a depth or surface test. */
template<typename Vec> inline bool usable(const Vec &a, const Vec &b, double radius)
{
  if (!std::isfinite(radius) || radius <= 0.0) { return false; }
  double normalized_length_sq = 0.0;
  for (int k = 0; k < 3; ++k) {
    if (!std::isfinite(a[k]) || !std::isfinite(b[k])) { return false; }
    const double delta = (double(b[k]) - double(a[k])) / radius;
    normalized_length_sq += delta * delta;
  }
  return normalized_length_sq > 0.0 && normalized_length_sq <= 16.0;
}

template<typename Vec> inline double point_distance_sq(const Vec &p, const Vec &a, const Vec &b)
{
  double dot = 0.0, length_sq = 0.0;
  for (int k = 0; k < 3; ++k) {
    const double delta = double(b[k]) - double(a[k]);
    dot += (double(p[k]) - double(a[k])) * delta;
    length_sq += delta * delta;
  }
  const double u = length_sq > 0.0 ? std::clamp(dot / length_sq, 0.0, 1.0) : 0.0;
  double dist = 0.0;
  for (int k = 0; k < 3; ++k) {
    const double delta = (double(p[k]) - double(a[k])) -
                         u * (double(b[k]) - double(a[k]));
    dist += delta * delta;
  }
  return dist;
}

/* Conservative broad phase: segment against radius-inflated AABB. */
template<typename Vec>
inline bool bounds_overlap(const Vec &a, const Vec &b, const Vec &lo, const Vec &hi,
                           double radius)
{
  double enter = 0.0, exit = 1.0;
  for (int k = 0; k < 3; ++k) {
    const double low = double(lo[k]) - radius, high = double(hi[k]) + radius;
    const double start = a[k], delta = double(b[k]) - start;
    if (delta == 0.0) {
      if (start < low || start > high) { return false; }
      continue;
    }
    const double t1 = (low - start) / delta, t2 = (high - start) / delta;
    enter = std::max(enter, std::min(t1, t2));
    exit = std::min(exit, std::max(t1, t2));
    if (enter > exit) { return false; }
  }
  return true;
}

}  // namespace blender::ed::sculpt_paint::facesets_sweep_v18
