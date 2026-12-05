/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cmath>

namespace blender::bke::multires_journal {
/* The caller has validated extents, finite [0,1] inputs and a nested lattice
 * (fine_intervals divisible by coarse_intervals). The fine grid and source
 * do not alias. Scratch has coarse_side^2 floats. No fine-sized allocation.
 * Compute the complete delta BEFORE overwriting any of its anchor samples.
 * No-op is exact, and edited anchors take the requested source value. */
inline bool apply_fine_mask_delta(float *fine, int fine_side,
                                 const float *source,int coarse_side,float *delta)
{
  const int stride=(fine_side-1)/(coarse_side-1);
  bool changed=false;
  for(int y=0;y<coarse_side;++y) for(int x=0;x<coarse_side;++x) {
    const int i=y*coarse_side+x;
    delta[i]=source[i]-fine[(y*stride)*fine_side+x*stride];
    changed|=delta[i]!=0.0f;
  }
  if(!changed) return false;
  for(int y=0;y<fine_side;++y) for(int x=0;x<fine_side;++x) {
    const int cy=y/stride,cx=x/stride;
    const int i=y*fine_side+x;
    if(x%stride==0 && y%stride==0) {
      fine[i]=source[cy*coarse_side+cx];
      continue;
    }
    const int nx=std::min(cx+1,coarse_side-1),ny=std::min(cy+1,coarse_side-1);
    const float u=float(x%stride)/float(stride),v=float(y%stride)/float(stride);
    const float change=delta[cy*coarse_side+cx]*((1.0f-u)*(1.0f-v))+
                       delta[cy*coarse_side+nx]*(u*(1.0f-v))+
                       delta[ny*coarse_side+nx]*(u*v)+
                       delta[ny*coarse_side+cx]*((1.0f-u)*v);
    if(change!=0.0f) fine[i]=std::clamp(fine[i]+change,0.0f,1.0f);
  }
  return true;
}
/* Pure subdivision of an independent mask: evaluate from its OWN lattice,
 * not from the coarser displacement lattice. Equal-level copies and retained
 * anchors preserve the original float words (including signed zero).
 * Caller validates extents, finite values and non-aliasing. */
inline void refine_mask_from_own_lattice(const float *source, int source_side,
                                         float *target, int target_side)
{
  const int stride = (target_side - 1) / (source_side - 1);
  for (int y = 0; y < target_side; ++y) {
    for (int x = 0; x < target_side; ++x) {
      const int sx = x / stride, sy = y / stride;
      const int i = y * target_side + x;
      if (x % stride == 0 && y % stride == 0) {
        target[i] = source[sy * source_side + sx];
        continue;
      }
      const int nx = std::min(sx + 1, source_side - 1);
      const int ny = std::min(sy + 1, source_side - 1);
      const float u = float(x % stride) / float(stride);
      const float v = float(y % stride) / float(stride);
      const float a = source[sy * source_side + sx] * (1.0f - u) +
                      source[sy * source_side + nx] * u;
      const float b = source[ny * source_side + sx] * (1.0f - u) +
                      source[ny * source_side + nx] * u;
      target[i] = std::clamp(a * (1.0f - v) + b * v, 0.0f, 1.0f);
    }
  }
}
}  // namespace blender::bke::multires_journal
