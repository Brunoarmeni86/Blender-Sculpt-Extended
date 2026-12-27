/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstdint>
namespace blender::ed::sculpt_paint::polypaint_uv_v01 {
/* Independent RGBA consumer: coverage and alpha are not geometry ownership.
 * Caller owns exclusive pixel access and supplies native bilinear samples. */
struct ColorPixelConsumer {
  float *pixels;
  uint16_t *coverage;
  int sample_count;

  void accumulate(const int index, const uint16_t bit, const float rgba[4]) const
  {
    if (coverage[index] & bit) return;
    float *dst = pixels + int64_t(index)*4;
    const float alpha = std::clamp(rgba[3], 0.0f, 1.0f);
    for (int k=0;k<3;k++) dst[k] += rgba[k]*alpha;
    dst[3] += alpha;
    coverage[index] |= bit;
  }

  void finalize(const int index) const
  {
    if (!coverage[index]) return;
    float *dst = pixels + int64_t(index)*4;
    const float alpha_sum = dst[3];
    if (alpha_sum > 0.0f) {
      for (int k=0;k<3;k++) dst[k] /= alpha_sum;
    }
    dst[3] = alpha_sum / float(sample_count);
  }
};


} // namespace blender::ed::sculpt_paint::polypaint_uv_v01
