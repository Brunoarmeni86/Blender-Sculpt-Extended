/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace blender::bke::xperf {

/* XP02-N3A layout extracted from the isolated normal-band model.
 * No owner, revision, lease or native storage authority is implied. */
using NormalBits = std::array<uint32_t, 3>;
struct NormalBandLayout {
  uint64_t side = 0, area = 0, band = 0;

  bool init(uint64_t s)
  {
    if (!s || s > std::numeric_limits<uint64_t>::max() / s) {
      return false;
    }
    side = s;
    area = s * s;
    band = s <= 4 ? area : area - (s - 4) * (s - 4);
    return true;
  }

  bool index(uint64_t x, uint64_t y, uint64_t &i) const
  {
    if (x >= side || y >= side) return false;
    if (side <= 4 || y < 2) { i = y * side + x; return true; }
    if (y >= side - 2) { i = band - (side - y) * side + x; return true; }
    if (x < 2) { i = 2 * side + (y - 2) * 4 + x; return true; }
    if (x >= side - 2) { i = 2 * side + (y - 2) * 4 + 2 + x - (side - 2); return true; }
    return false;
  }

  bool payload_count(uint64_t grids, uint64_t budget, uint64_t &count) const
  {
    if (!grids || !band || grids > budget / sizeof(NormalBits) / band ||
        grids > std::numeric_limits<std::size_t>::max() / sizeof(NormalBits) / band)
    {
      return false;
    }
    count = grids * band;
    return true;
  }

  /* Visit packed order without traversing strict interior. Independent of
   * index() so a roundtrip can catch indexing/ordering mistakes. */
  template<class Emit> bool visit(Emit emit) const
  {
    if (!side) return false;
    uint64_t i = 0;
    for (uint64_t y = 0; y < side; ++y) {
      if (side <= 4 || y < 2 || y >= side - 2) {
        for (uint64_t x = 0; x < side; ++x) emit(x, y, i++);
      }
      else {
        for (uint64_t x = 0; x < 2; ++x) emit(x, y, i++);
        for (uint64_t x = side - 2; x < side; ++x) emit(x, y, i++);
      }
    }
    return i == band;
  }
};

}  // namespace blender::bke::xperf
