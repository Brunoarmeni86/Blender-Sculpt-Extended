/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

/* Independent aggregation of reconstructed object-space positions.
 * Distances are not acceptance tolerances. No geometry writes. */
namespace blender::bke::multires_reconstruction_audit {

struct Metrics {
  uint64_t samples = 0, bit_changed = 0, nonfinite = 0;
  double squared_sum = 0.0, squared_max = 0.0;

  template<typename A, typename B> void add(const A &target, const B &reconstructed)
  {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    ++samples;
    bool changed = false, finite = true;
    double squared = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
      const float x = target[axis], y = reconstructed[axis];
      changed |= std::memcmp(&x, &y, sizeof(float)) != 0;
      if (!std::isfinite(x) || !std::isfinite(y)) {
        finite = false;
      }
      else {
        const double delta = double(y) - double(x);
        squared += delta * delta;
      }
    }
    bit_changed += changed;
    if (!finite) {
      ++nonfinite;
      return;
    }
    squared_sum += squared;
    if (squared > squared_max) {
      squared_max = squared;
    }
  }

  bool comparable() const { return samples > 0 && nonfinite == 0; }
  double maximum() const
  {
    return comparable() ? std::sqrt(squared_max) : std::numeric_limits<double>::quiet_NaN();
  }
  double rms() const
  {
    return comparable() ? std::sqrt(squared_sum / double(samples)) :
                          std::numeric_limits<double>::quiet_NaN();
  }
};

struct Partition {
  Metrics selected_interior, selected_boundary, excluded_interior, excluded_boundary;

  Metrics &get(bool selected, bool boundary)
  {
    if (selected) {
      return boundary ? selected_boundary : selected_interior;
    }
    return boundary ? excluded_boundary : excluded_interior;
  }
};

}  // namespace blender::bke::multires_reconstruction_audit
