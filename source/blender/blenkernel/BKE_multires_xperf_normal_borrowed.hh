/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_xperf_normal_hybrid.hh"
#include <cmath>

namespace blender::bke::xperf {

/* 257x257 is the S300 L9 grid: 65536 excludes it by 513 samples.
 * Only the borrowed diagnostic raises its bound. */
inline constexpr uint64_t borrowed_normal_sample_limit = UINT64_C(257) * 257;

/* F20-B1b/B3a: speculative single-grid tile cache, NOT a native producer
 * revision or an immutable geometry snapshot. Never retain a source pointer
 * or coordinate copy. Every hit and every rebuilt sample is verified against
 * current dense finite bits within the caller's existing read interval.
 * A local cache generation is an allocation identity only. On a stale hit,
 * retire this grid's cache and retry once. Other grid candidates are untouched.
 * No dense retirement is permitted by this class. */
template<class Value> class VerifiedBorrowedNormalGrid {
  std::unique_ptr<NormalTileCache> cache_;
  int side_ = 0;
  static constexpr NormalCacheScope scope_{1,1,1,1,1};

  static NormalBits bits(const Value &v)
  {
    NormalBits b{};
    for (int k = 0; k < 3; ++k) {
      const float f = v[k];
      std::memcpy(&b[k], &f, sizeof(float));
    }
    return b;
  }

  static bool equal(const Value &v, const NormalBits &b)
  {
    for (int k = 0; k < 3; ++k) {
      float f;
      std::memcpy(&f, &b[k], sizeof(float));
      if (!std::isfinite(f) || !std::isfinite(v[k])) return false;
    }
    return bits(v) == b;
  }

 public:
  void reset()
  {
    cache_.reset();
    side_ = 0;
  }
  uint64_t bytes() const { return cache_ ? cache_->bytes() : 0; }

  /* Caller scratch may have partial writes on failure; discard all of it.
   * Position/normal providers must stay quiescent for the entire call. */
  template<class Dense, class Quad, class Combine, class Emit>
  bool read(int side, Dense dense, Quad quad, Combine combine, Emit emit,
            HybridReadStats &stats, bool &retried)
  {
    stats = {};
    retried = false;
    NormalBandLayout layout;
    if (side < 5 || !layout.init(uint64_t(side)) || layout.area > borrowed_normal_sample_limit) {
      reset();
      return false;
    }
    if (side != side_) reset();
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!cache_) {
        std::unique_ptr<NormalTileCache> fresh(new (std::nothrow) NormalTileCache());
        if (!fresh || !fresh->bind(scope_,1,side,17,1024 * 1024) ||
            !fresh->advance(scope_,0,1)) return false;
        cache_ = std::move(fresh);
        side_ = side;
      }
      HybridReadStats pass;
      bool valid = true, stale = false;
      /* Read the history-sensitive band directly. Do not retain it across
       * calls: that would require native normal producer authority. */
      if (!layout.visit([&](uint64_t x,uint64_t y,uint64_t) {
            const Value v = dense(int(x),int(y));
            valid &= equal(v,bits(v));
            emit(int(x),int(y),v);
            ++pass.band;
          }) || !valid) {
        reset();
        return false;
      }
      for (int y = 2; valid && y < side-2; y += normal_tile_side) {
        for (int x = 2; valid && x < side-2; x += normal_tile_side) {
          const int w = std::min(normal_tile_side,side-2-x);
          const int h = std::min(normal_tile_side,side-2-y);
          const NormalTileKey key{0,1,x,y};
          NormalTileBits tile{};
          int cw = 0, ch = 0;
          const bool hit = cache_->get(scope_,key,cw,ch,tile);
          if (hit) {
            ++pass.hits;
            valid = cw == w && ch == h;
          }
          else {
            ++pass.misses;
            valid = normal_tile<Value>(side,x,y,w,h,quad,combine,
                [&](int a,int b,const Value &v) {
                  tile[(b-y)*normal_tile_side+a-x] = bits(v);
                });
          }
          for (int j=0; valid && j<h; ++j) {
            for (int i=0; valid && i<w; ++i) {
              const auto &b = tile[j*normal_tile_side+i];
              const Value ref = dense(x+i,y+j);
              if (!equal(ref,b)) {
                valid = false;
                stale = hit;
                break;
              }
              Value v{};
              for (int k=0;k<3;++k) {
                float f;
                std::memcpy(&f,&b[k],sizeof(float));
                v[k]=f;
              }
              emit(x+i,y+j,v);
              ++pass.interior;
            }
          }
          if (valid && !hit) valid = cache_->put(scope_,key,w,h,tile);
        }
      }
      stats = pass;
      if (valid && pass.band + pass.interior == layout.area) return true;
      reset();
      if (!stale || attempt != 0) return false;
      retried = true;
    }
    return false;
  }
};

/* F22-I1: bounded observational history owned by one CCG instance. Reuses
 * the verified borrowed provider; never returns normals to a native consumer.
 * Each replay must check the current dense reference, not a dirty flag.
 * No pointer, revision authority, or native lease is retained here. */
template<class Value> class BorrowedNormalHistory {
 public:
  static constexpr size_t capacity = 8;

 private:
  struct Entry {
    int grid = -1;
    VerifiedBorrowedNormalGrid<Value> candidate;
  };
  std::array<Entry, capacity> slots_;
  uint64_t generation_ = 0;
  int grids_ = 0, side_ = 0;
  size_t next_ = 0;

 public:
  void reset()
  {
    for (auto &entry : slots_) {
      entry.candidate.reset();
      entry.grid = -1;
    }
    generation_ = 0;
    grids_ = side_ = 0;
    next_ = 0;
  }

  bool begin(uint64_t generation, int grids, int side)
  {
    if (!generation || grids <= 0 || side < 5 ||
        uint64_t(side) * uint64_t(side) > borrowed_normal_sample_limit) {
      reset();
      return false;
    }
    if (generation_ != generation || grids_ != grids || side_ != side) {
      reset();
      generation_ = generation;
      grids_ = grids;
      side_ = side;
    }
    return true;
  }

  int grid_at(size_t slot) const { return slot < capacity ? slots_[slot].grid : -1; }
  uint64_t bytes() const
  {
    uint64_t total = 0;
    for (const auto &entry : slots_) total += entry.candidate.bytes();
    return total;
  }

  template<class Observe> bool observe(int grid, Observe observe)
  {
    if (!generation_ || grid < 0 || grid >= grids_) return false;
    Entry *entry = nullptr;
    for (auto &slot : slots_) {
      if (slot.grid == grid) {
        entry = &slot;
        break;
      }
    }
    if (!entry) {
      for (auto &slot : slots_) {
        if (slot.grid == -1) {
          entry = &slot;
          break;
        }
      }
      if (!entry) {
        entry = &slots_[next_];
        next_ = (next_ + 1) % capacity;
      }
      entry->candidate.reset();
      entry->grid = grid;
    }
    if (observe(entry->candidate)) return true;
    entry->candidate.reset();
    entry->grid = -1;
    return false;
  }
};

}  // namespace blender::bke::xperf
