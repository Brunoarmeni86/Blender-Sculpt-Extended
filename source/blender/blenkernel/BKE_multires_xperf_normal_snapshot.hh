/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_xperf_normal_hybrid.hh"
#include <cmath>

namespace blender::bke::xperf {

/* F20-A2: bounded immutable single-grid candidate. Own positions, never
 * borrow CCG memory between reads. Reuse requires exact current geometry;
 * each output is also checked against current dense normals before use.
 * Not a producer revision, not a native lease, not a memory optimization. */
template<class Value> class VerifiedHybridSnapshot {
  std::unique_ptr<Value[]> positions_;
  std::unique_ptr<HybridNormalView> view_;
  int side_ = 0, area_ = 0;
  static constexpr NormalCacheScope scope_{1,1,1,1,1};

  static bool equal(const Value &a, const Value &b)
  {
    for (int k = 0; k < 3; ++k) {
      const float x = a[k], y = b[k];
      if (!std::isfinite(x) || !std::isfinite(y) ||
          std::memcmp(&x, &y, sizeof(float))) return false;
    }
    return true;
  }
  static NormalBits bits(const Value &v)
  {
    NormalBits b{};
    for (int k = 0; k < 3; ++k) {
      const float f = v[k];
      std::memcpy(&b[k], &f, sizeof(float));
    }
    return b;
  }

 public:
  void reset()
  {
    view_.reset();
    positions_.reset();
    side_ = area_ = 0;
  }
  uint64_t bytes() const
  {
    return view_ ? view_->bytes() + uint64_t(area_) * sizeof(Value) : 0;
  }

  /* Output is caller-owned scratch and MUST be discarded on false.
   * Rebuilding a candidate never changes the current native data. */
  template<class Position, class Dense, class Quad, class Combine, class Emit>
  bool read(int side, Position position, Dense dense, Quad quad, Combine combine,
            Emit emit, HybridReadStats &stats, bool &reused)
  {
    stats = {};
    reused = false;
    if (side < 5 || int64_t(side) * side > 65536) {
      reset();
      return false;
    }
    const int area = side * side;
    if (view_ && side == side_) {
      reused = true;
      for (int i = 0; i < area; ++i) {
        if (!equal(positions_[i], position(i))) {
          reused = false;
          break;
        }
      }
    }
    if (!reused) {
      reset();
      std::unique_ptr<Value[]> positions(new (std::nothrow) Value[size_t(area)]);
      std::unique_ptr<HybridNormalView> view(new (std::nothrow) HybridNormalView());
      if (!positions || !view) return false;
      for (int i = 0; i < area; ++i) {
        positions[i] = position(i);
        if (!equal(positions[i], positions[i])) return false;
      }
      /* Max 17 resident tiles; explicit budget for band and cache.
       * Position snapshot is independently bounded by 65536 values. */
      if (!view->bind(scope_,1,side,17,1024 * 1024,
                      [&](uint64_t,int x,int y) { return bits(dense(y*side+x)); })) return false;
      positions_ = std::move(positions);
      view_ = std::move(view);
      side_ = side;
      area_ = area;
    }
    bool exact = true;
    const bool complete = view_->template read_grid<Value>(
        scope_,0,[&](uint64_t,int x,int y) { return quad(positions_.get(),side,x,y); },
        combine,[&](int x,int y,const NormalBits &b) {
          Value value{};
          for (int k = 0; k < 3; ++k) {
            float f;
            std::memcpy(&f,&b[k],sizeof(float));
            value[k] = f;
          }
          const int i = y*side+x;
          exact &= equal(value,dense(i));
          emit(i,value);
        },stats);
    if (!complete || !exact || stats.band + stats.interior != uint64_t(area)) {
      reset();
      return false;
    }
    return true;
  }
};

}  // namespace blender::bke::xperf
