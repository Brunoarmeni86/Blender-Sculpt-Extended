/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_xperf_normal_band.hh"
#include "BKE_multires_xperf_normal_tile.hh"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace blender::bke::xperf {

/* F19-C1b: verification-only provider. Read the current dense band, rebuild
 * strict interior via native-order tiles, compare EVERY output against the
 * same quiescent dense grid. The caller owns scratch, and must discard ALL
 * outputs on false. No cross-call cache, lifetime proof or producer claim. */
struct NormalProviderEvidence {
  uint64_t band = 0, interior = 0, changed = 0, nonfinite = 0;
};

template<class Value, class Dense, class Quad, class Combine, class Emit>
bool verified_normal_grid(int side, Dense dense, Quad quad, Combine combine,
                          Emit emit, NormalProviderEvidence &evidence)
{
  evidence = {};
  NormalBandLayout layout;
  if (side < 5 || !layout.init(uint64_t(side)) || layout.area > 65536) return false;
  const auto observe = [&](int x, int y, const Value &v, bool border) {
    const Value ref = dense(x, y);
    bool different = false, finite = true;
    for (int axis = 0; axis < 3; ++axis) {
      const float a = ref[axis], b = v[axis];
      different |= std::memcmp(&a, &b, sizeof(float)) != 0;
      finite &= std::isfinite(a) && std::isfinite(b);
    }
    evidence.changed += different;
    evidence.nonfinite += !finite;
    if (border) ++evidence.band;
    else ++evidence.interior;
    emit(x, y, v);
  };
  if (!layout.visit([&](uint64_t x, uint64_t y, uint64_t) {
        observe(int(x), int(y), dense(int(x), int(y)), true);
      })) return false;
  for (int y = 2; y < side - 2; y += normal_tile_side) {
    for (int x = 2; x < side - 2; x += normal_tile_side) {
      const int w = std::min(normal_tile_side, side - 2 - x);
      const int h = std::min(normal_tile_side, side - 2 - y);
      if (!normal_tile<Value>(side, x, y, w, h, quad, combine,
                              [&](int a, int b, const Value &v) {
                                observe(a, b, v, false);
                              })) return false;
    }
  }
  return evidence.band == layout.band &&
         evidence.interior == layout.area - layout.band &&
         !evidence.changed && !evidence.nonfinite;
}

}  // namespace blender::bke::xperf
