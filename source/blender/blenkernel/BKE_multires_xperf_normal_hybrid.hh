/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_xperf_normal_cache.hh"
#include <cstring>
#include <utility>

namespace blender::bke::xperf {

/* F20-A1: immutable detached snapshot, no dense normal buffer or borrowed
 * source stored by this class. Caller owns the immutable geometry and keeps
 * it unchanged through every read. No native CCG lease or mutable producer
 * admission. A new snapshot is mandatory after any source change. */
struct HybridReadStats {
  uint64_t band = 0, interior = 0, hits = 0, misses = 0;
};

class HybridNormalView {
  NormalBandLayout layout_{};
  NormalCacheScope scope_{};
  NormalTileCache cache_;
  std::unique_ptr<NormalBits[]> band_;
  uint64_t grids_ = 0, band_bytes_ = 0;

 public:
  HybridNormalView() = default;
  HybridNormalView(const HybridNormalView &) = delete;
  HybridNormalView &operator=(const HybridNormalView &) = delete;

  uint64_t bytes() const { return band_bytes_ + cache_.bytes(); }

  template<class Dense>
  bool bind(NormalCacheScope scope, uint64_t grids, int side, uint64_t slots,
            uint64_t budget, Dense dense)
  {
    if (band_ || side < 5 || !scope.valid()) return false;
    NormalBandLayout layout;
    uint64_t count = 0;
    if (!layout.init(uint64_t(side)) || !layout.payload_count(grids, budget, count) ||
        layout.area > uint64_t(std::numeric_limits<int>::max())) return false;
    const uint64_t band_bytes = count * sizeof(NormalBits);
    std::unique_ptr<NormalBits[]> band(new (std::nothrow) NormalBits[std::size_t(count)]);
    if (!band) return false;
    for (uint64_t g = 0; g < grids; ++g) {
      if (!layout.visit([&](uint64_t x, uint64_t y, uint64_t i) {
            band[g * layout.band + i] = dense(g, int(x), int(y));
          })) return false;
    }
    if (!cache_.bind(scope, grids, side, slots, budget - band_bytes)) return false;
    for (uint64_t g = 0; g < grids; ++g) {
      if (!cache_.advance(scope, g, 1)) {
        cache_.retire();
        return false;
      }
    }
    layout_ = layout;
    scope_ = scope;
    grids_ = grids;
    band_bytes_ = band_bytes;
    band_ = std::move(band);
    return true;
  }

  /* Reads copy values out. An unsuccessful read may have emitted a partial
   * grid; callers must discard it. Cache contains only immutable derived
   * tiles of this particular detached snapshot. No normal source callback. */
  template<class Value, class Quad, class Combine, class Emit>
  bool read_grid(NormalCacheScope scope, uint64_t grid, Quad quad, Combine combine,
                 Emit emit, HybridReadStats &stats)
  {
    if (!band_ || !(scope == scope_) || grid >= grids_) return false;
    if (!layout_.visit([&](uint64_t x, uint64_t y, uint64_t i) {
          emit(int(x), int(y), band_[grid * layout_.band + i]);
          ++stats.band;
        })) return false;
    const int side = int(layout_.side);
    for (int y = 2; y < side - 2; y += normal_tile_side) {
      for (int x = 2; x < side - 2; x += normal_tile_side) {
        const int w = std::min(normal_tile_side, side - 2 - x);
        const int h = std::min(normal_tile_side, side - 2 - y);
        const NormalTileKey key{grid, 1, x, y};
        NormalTileBits tile{};
        int cw = 0, ch = 0;
        if (cache_.get(scope, key, cw, ch, tile)) {
          if (cw != w || ch != h) return false;
          ++stats.hits;
        }
        else {
          ++stats.misses;
          if (!normal_tile<Value>(side, x, y, w, h,
                  [&](int a, int b) { return quad(grid, a, b); }, combine,
                  [&](int a, int b, const Value &v) {
                    NormalBits &bits = tile[(b - y) * normal_tile_side + a - x];
                    for (int axis = 0; axis < 3; ++axis) {
                      const float component = v[axis];
                      std::memcpy(&bits[axis], &component, sizeof(float));
                    }
                  }) || !cache_.put(scope, key, w, h, tile)) return false;
        }
        for (int j = 0; j < h; ++j) {
          for (int i = 0; i < w; ++i) {
            emit(x+i, y+j, tile[j * normal_tile_side + i]);
            ++stats.interior;
          }
        }
      }
    }
    return true;
  }

  /* No rebinding with a changed source. Retire on unknown writes. */
  void retire()
  {
    cache_.retire();
    band_.reset();
    band_bytes_ = 0;
  }
};

}  // namespace blender::bke::xperf
