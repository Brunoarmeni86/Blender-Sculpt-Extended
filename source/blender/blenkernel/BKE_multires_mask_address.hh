/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>

namespace blender::bke::multires_journal {
/* Multires grid coordinate in its own domain. Same nearest-sample arithmetic
 * as the existing native reshape reader. No assumption of equal geometry
 * and mask levels. A returned index does not prove allocation validity. */
inline int mask_sample_index(const int level,const float u,const float v)
{
  if (level<1 || level>13 || !std::isfinite(u) || !std::isfinite(v) ||
      u<0.0f || u>1.0f || v<0.0f || v>1.0f) {
    return -1;
  }
  const int intervals=1<<(level-1),side=intervals+1;
  const int x=int(std::lround(u*float(intervals)));
  const int y=int(std::lround(v*float(intervals)));
  return y*side+x;
}
}  // namespace blender::bke::multires_journal
