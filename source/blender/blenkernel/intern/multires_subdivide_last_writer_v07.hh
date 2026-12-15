/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace blender::multires_subdivide_last_writer_v07 {

/* A geometry-only, per-worker table for one original grid. The last visit
 * in V06's ascending face/y/x order owns each sample. Preserve the exact
 * original PTex and grid coordinates, not reconstructed coordinates. */
struct Sample {
  int face = -1;
  float ptex_u = 0.0f, ptex_v = 0.0f;
  float grid_u = 0.0f, grid_v = 0.0f;
};

class LastWriter {
  int side_ = 0;
  int grid_ = -1;
  std::size_t covered_ = 0;
  std::size_t visits_ = 0;
  bool valid_ = false;
  std::vector<Sample> samples_;

 public:
  static constexpr int max_side = 129;

  bool reset(const int side, const int grid)
  {
    valid_ = side >= 2 && side <= max_side && grid >= 0;
    covered_ = visits_ = 0;
    side_ = side;
    grid_ = grid;
    if (!valid_) {
      return false;
    }
    samples_.assign(std::size_t(side) * side, Sample{});
    return true;
  }

  /* Only accept exact dyadic lattice coordinates. If a layout is not
   * supported or has holes, the caller falls back before any output writes. */
  void record(const int face, const float pu, const float pv,
              const int grid, const float u, const float v)
  {
    ++visits_;
    if (!valid_) {
      return;
    }
    if (face < 0 || grid != grid_ || !std::isfinite(pu) || !std::isfinite(pv) ||
        !std::isfinite(u) || !std::isfinite(v) || pu < 0.0f || pu > 1.0f ||
        pv < 0.0f || pv > 1.0f || u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
      valid_ = false;
      return;
    }
    const float fx = u * (side_ - 1);
    const float fy = v * (side_ - 1);
    const int x = int(std::lround(fx));
    const int y = int(std::lround(fy));
    if (fx != float(x) || fy != float(y) || x < 0 || x >= side_ || y < 0 || y >= side_) {
      valid_ = false;
      return;
    }
    Sample &sample = samples_[std::size_t(y) * side_ + x];
    covered_ += sample.face == -1;
    sample = {face, pu, pv, u, v};
  }

  bool complete() const
  {
    return valid_ && covered_ == samples_.size();
  }

  std::size_t visits() const
  {
    return visits_;
  }

  const std::vector<Sample> &samples() const
  {
    return samples_;
  }
};

}  // namespace blender::multires_subdivide_last_writer_v07
