/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

/* Multires Polypaint V0.2a: CPU interpolation and coarse-edit transfer.
 * CCG UV coordinates: (0,0) face center, (1,0) next edge,
 * (0,1) previous edge, (1,1) original mesh corner.
 * This header depends on no Blender runtime so its exact math can be tested
 * with sanitizers before attempting a Blender Windows compile. */
#include <algorithm>
#include <cmath>

namespace blender::bke::multires_polypaint_cpu {

inline bool valid_side(int side)
{
  return side >= 2 && side <= 4097 && ((side - 1) & (side - 2)) == 0;
}

/* Base patch order: center / forward edge / backward edge / corner. */
inline void sample_patch(const float patch[4][4], const float u, const float v, float out[4])
{
  const float s = std::clamp(u, 0.0f, 1.0f);
  const float t = std::clamp(v, 0.0f, 1.0f);
  for (int c = 0; c < 4; c++) {
    const float a = patch[0][c] * (1.0f - s) + patch[1][c] * s;
    const float b = patch[2][c] * (1.0f - s) + patch[3][c] * s;
    out[c] = a * (1.0f - t) + b * t;
  }
}

/* Initialize an unpublished grid directly from the base patch, preserving
 * the legacy horizontal-then-vertical interpolation order. Disjoint row
 * ranges may be initialized in parallel. Validate ranges before any store. */
inline bool fill_patch_rows(const float patch[4][4],
                            const int side,
                            const int y_begin,
                            const int y_end,
                            float (*colors)[4])
{
  if (!patch || !colors || !valid_side(side) || y_begin<0 ||
      y_end<y_begin || y_end>side) return false;
  for (int y=y_begin;y<y_end;++y) {
    const float v=float(y)/float(side-1);
    for (int x=0;x<side;++x) {
      sample_patch(patch,float(x)/float(side-1),v,colors[y*side+x]);
    }
  }
  return true;
}

struct ResampleCoordinate {
  int lower,upper;
  float fraction;
};

/* Same float coordinate formula as the existing native resampler.
 * One reusable table per level transition, independent of page count. */
inline ResampleCoordinate resample_coordinate(int i,int old_side,int new_side)
{
  const float value=float(i)*float(old_side-1)/float(new_side-1);
  const int lower=int(value);
  return {lower,std::min(lower+1,old_side-1),value-lower};
}

inline void resample_pixel(const float (*source)[4],int old_side,
                           ResampleCoordinate x,ResampleCoordinate y,float out[4])
{
  for (int c=0;c<4;++c) {
    const float a=source[y.lower*old_side+x.lower][c]*(1.0f-x.fraction)+
                  source[y.lower*old_side+x.upper][c]*x.fraction;
    const float b=source[y.upper*old_side+x.lower][c]*(1.0f-x.fraction)+
                  source[y.upper*old_side+x.upper][c]*x.fraction;
    out[c]=a*(1.0f-y.fraction)+b*y.fraction;
  }
}

inline bool sample_grid(const float (*colors)[4],
                        const int side,
                        const float u,
                        const float v,
                        float out[4])
{
  if (!out || !colors || !valid_side(side) || !std::isfinite(u) || !std::isfinite(v)) {
    return false;
  }
  const float fx = std::clamp(u, 0.0f, 1.0f) * float(side - 1);
  const float fy = std::clamp(v, 0.0f, 1.0f) * float(side - 1);
  const int x0 = int(fx), y0 = int(fy);
  const int x1 = std::min(x0 + 1, side - 1), y1 = std::min(y0 + 1, side - 1);
  const float dx = fx - x0, dy = fy - y0;
  for (int c = 0; c < 4; c++) {
    const float a = colors[y0 * side + x0][c] * (1.0f - dx) +
                    colors[y0 * side + x1][c] * dx;
    const float b = colors[y1 * side + x0][c] * (1.0f - dx) +
                    colors[y1 * side + x1][c] * dx;
    out[c] = a * (1.0f - dy) + b * dy;
  }
  return true;
}

/* Add an interpolated low-frequency difference into an already-persisted
 * high-resolution grid. The high-frequency residual is not resampled or
 * flattened: only an additive local correction is introduced. */
inline bool add_coarse_delta(float (*colors)[4],
                             const int master_side,
                             const int paint_side,
                             const int paint_x,
                             const int paint_y,
                             const float delta[4])
{
  if (!colors || !delta || !valid_side(master_side) || !valid_side(paint_side) ||
      master_side < paint_side ||
      paint_x < 0 || paint_y < 0 || paint_x >= paint_side || paint_y >= paint_side)
  {
    return false;
  }
  for (int c = 0; c < 4; c++) {
    if (!std::isfinite(delta[c])) {
      return false;
    }
  }
  const float scale = float(master_side - 1) / float(paint_side - 1);
  const float cx = float(paint_x) * scale, cy = float(paint_y) * scale;
  const int x_start = std::max(0, int(std::floor(cx - scale)));
  const int x_end = std::min(master_side - 1, int(std::ceil(cx + scale)));
  const int y_start = std::max(0, int(std::floor(cy - scale)));
  const int y_end = std::min(master_side - 1, int(std::ceil(cy + scale)));
  for (int y = y_start; y <= y_end; y++) {
    const float wy = std::max(0.0f, 1.0f - std::abs(float(y) - cy) / scale);
    for (int x = x_start; x <= x_end; x++) {
      const float wx = std::max(0.0f, 1.0f - std::abs(float(x) - cx) / scale);
      const float w = wx * wy;
      for (int c = 0; c < 4; c++) {
        colors[y * master_side + x][c] += w * delta[c];
      }
    }
  }
  return true;
}
}  // namespace blender::bke::multires_polypaint_cpu
