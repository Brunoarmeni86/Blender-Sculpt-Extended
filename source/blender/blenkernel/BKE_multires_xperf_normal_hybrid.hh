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
  uint64_t explicit_samples = 0, explicit_tiles = 0;
  uint64_t streamed_tiles = 0;
};

class HybridNormalView {
  NormalBandLayout layout_{};
  NormalCacheScope scope_{};
  NormalTileCache cache_;
  std::unique_ptr<NormalBits[]> band_;
  uint64_t grids_ = 0, band_bytes_ = 0;
  /* F20-D2a: packed immutable exceptions, distinct from evictable derived
   * cache. Directory is row-major per grid; sentinel means reconstructible
   * only after exact classification under immutable source contract. */
  std::unique_ptr<uint64_t[]> exceptions_index_;
  std::unique_ptr<NormalBits[]> exceptions_;
  uint64_t tiles_per_axis_ = 0, index_bytes_ = 0, exception_count_ = 0;
  static constexpr uint64_t derived = UINT64_MAX;

 public:
  HybridNormalView() = default;
  HybridNormalView(const HybridNormalView &) = delete;
  HybridNormalView &operator=(const HybridNormalView &) = delete;

  uint64_t bytes() const
  {
    return band_bytes_ + cache_.bytes() + index_bytes_ + exception_count_ * sizeof(NormalBits);
  }
  uint64_t explicit_samples() const { return exception_count_; }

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

  /* Classify all strict-interior tiles against the exact dense bit source.
   * Any mismatch preserves the WHOLE tile (actual extent, not padding).
   * A missing producer certificate never implies zero or analytic parity.
   * The dense and quad sources must remain unchanged across classification,
   * capture, verification and subsequent read. This is detached only.
   * Directory and exception backing are charged before base bind; no
   * full-size temporary normal copy or per-tile allocation. */
  template<class Value, class Dense, class Quad, class Combine>
  bool bind_adaptive(NormalCacheScope scope, uint64_t grids, int side,
                     uint64_t slots, uint64_t budget, Dense dense,
                     Quad quad, Combine combine)
  {
    if (band_ || side < 5 || !scope.valid()) return false;
    NormalBandLayout layout;
    uint64_t band_count = 0;
    if (!layout.init(uint64_t(side)) ||
        layout.area > uint64_t(std::numeric_limits<int>::max()) ||
        !layout.payload_count(grids,budget,band_count)) return false;
    const uint64_t band_bytes = band_count * sizeof(NormalBits);
    const uint64_t axis = (uint64_t(side)-4+normal_tile_side-1)/normal_tile_side;
    const uint64_t per_grid = axis*axis;
    if (grids > (budget-band_bytes)/sizeof(uint64_t)/per_grid ||
        grids > std::numeric_limits<std::size_t>::max()/sizeof(uint64_t)/per_grid)
      return false;
    const uint64_t entries = grids*per_grid;
    const uint64_t index_bytes = entries*sizeof(uint64_t);
    const uint64_t available = budget-band_bytes-index_bytes;
    std::unique_ptr<uint64_t[]> directory(new (std::nothrow) uint64_t[std::size_t(entries)]);
    if (!directory) return false;
    uint64_t used = 0, entry = 0;
    for (uint64_t g=0;g<grids;++g) {
      for (int y=2;y<side-2;y+=normal_tile_side) {
        for (int x=2;x<side-2;x+=normal_tile_side) {
          const int w=std::min(normal_tile_side,side-2-x);
          const int h=std::min(normal_tile_side,side-2-y);
          bool exact=true;
          if (!normal_tile<Value>(side,x,y,w,h,
                [&](int a,int b){return quad(g,a,b);},combine,
                [&](int a,int b,const Value &v){
                  NormalBits bits{};
                  for (int k=0;k<3;++k) {
                    const float component=v[k];
                    std::memcpy(&bits[k],&component,sizeof(float));
                  }
                  exact &= bits==dense(g,a,b);
                })) return false;
          directory[entry++]=exact?derived:used;
          if (!exact) {
            const uint64_t n=uint64_t(w)*h;
            if (n>available/sizeof(NormalBits)-used ||
                n>std::numeric_limits<std::size_t>::max()/sizeof(NormalBits)-used)
              return false;
            used+=n;
          }
        }
      }
    }
    if (entry!=entries) return false;
    std::unique_ptr<NormalBits[]> exceptions;
    if (used) {
      exceptions.reset(new (std::nothrow) NormalBits[std::size_t(used)]);
      if (!exceptions) return false;
    }
    entry=0;
    for (uint64_t g=0;g<grids;++g) {
      for (int y=2;y<side-2;y+=normal_tile_side) {
        for (int x=2;x<side-2;x+=normal_tile_side) {
          const uint64_t offset=directory[entry++];
          if (offset==derived) continue;
          const int w=std::min(normal_tile_side,side-2-x);
          const int h=std::min(normal_tile_side,side-2-y);
          for (int j=0;j<h;++j) for (int i=0;i<w;++i)
            exceptions[offset+uint64_t(j)*w+i]=dense(g,x+i,y+j);
        }
      }
    }
    if (!bind(scope,grids,side,slots,budget-index_bytes-used*sizeof(NormalBits),dense))
      return false;
    exceptions_index_=std::move(directory);
    exceptions_=std::move(exceptions);
    tiles_per_axis_=axis;
    index_bytes_=index_bytes;
    exception_count_=used;
    return true;
  }

  /* Reads copy values out. An unsuccessful read may have emitted a partial
   * grid; callers must discard it. Cache contains only immutable derived
   * tiles of this particular detached snapshot. No normal source callback. */
  template<class Value, class Quad, class Combine, class Emit>
  bool read_grid(NormalCacheScope scope, uint64_t grid, Quad quad, Combine combine,
                 Emit emit, HybridReadStats &stats, bool cache_derived = true)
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
        if (exceptions_index_) {
          const uint64_t entry=grid*tiles_per_axis_*tiles_per_axis_+
                               uint64_t((y-2)/normal_tile_side)*tiles_per_axis_+
                               uint64_t((x-2)/normal_tile_side);
          const uint64_t offset=exceptions_index_[entry];
          if (offset!=derived) {
            if (!exceptions_ || offset>exception_count_ ||
                uint64_t(w)*h>exception_count_-offset) return false;
            for (int j=0;j<h;++j) for (int i=0;i<w;++i) {
              emit(x+i,y+j,exceptions_[offset+uint64_t(j)*w+i]);
              ++stats.interior;
              ++stats.explicit_samples;
            }
            ++stats.explicit_tiles;
            continue;
          }
        }
        const NormalTileKey key{grid, 1, x, y};
        NormalTileBits tile{};
        int cw = 0, ch = 0;
        if (cache_derived && cache_.get(scope, key, cw, ch, tile)) {
          if (cw != w || ch != h) return false;
          ++stats.hits;
        }
        else {
          if (cache_derived) ++stats.misses;
          else ++stats.streamed_tiles;
          if (!normal_tile<Value>(side, x, y, w, h,
                  [&](int a, int b) { return quad(grid, a, b); }, combine,
                  [&](int a, int b, const Value &v) {
                    NormalBits &bits = tile[(b - y) * normal_tile_side + a - x];
                    for (int axis = 0; axis < 3; ++axis) {
                      const float component = v[axis];
                      std::memcpy(&bits[axis], &component, sizeof(float));
                    }
                  }) || (cache_derived && !cache_.put(scope, key, w, h, tile))) return false;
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
    exceptions_index_.reset();
    exceptions_.reset();
    tiles_per_axis_=index_bytes_=exception_count_=0;
  }
};

}  // namespace blender::bke::xperf
