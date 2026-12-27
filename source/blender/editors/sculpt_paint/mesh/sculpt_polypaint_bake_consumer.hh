/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstdint>
#include <cmath>
#include "BKE_multires_sculpt_layers.hh"
#include "BLI_span.hh"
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


/* A group borrows independently prepared color patches and output buffers.
 * Admission must establish equal UV tile, resolution and sample pattern,
 * exclusive pixel ownership, and non-aliasing destinations before writing. */
struct ColorPatchConsumer {
  ColorPixelConsumer output;
  const bke::multires_layers::PolypaintBakePatch *patch;
};

inline bool sample_color_group(const Span<ColorPatchConsumer> group,
                               const int index,
                               const uint16_t bit,
                               const float u,
                               const float v)
{
  constexpr int max_consumers = 4;
  if (group.is_empty() || group.size() > max_consumers) return false;
  float rgba[max_consumers][4];
  bool pending[max_consumers] = {};
  for (int i=0; i<group.size(); ++i) {
    const ColorPatchConsumer &consumer = group[i];
    if (consumer.output.coverage[index] & bit) continue;
    if (!consumer.patch ||
        !bke::multires_layers::polypaint_bake_patch_sample(*consumer.patch,u,v,rgba[i])) {
      return false;
    }
    for (const float value : rgba[i]) if (!std::isfinite(value)) return false;
    pending[i] = true;
  }
  /* Commit only after every requested sample has passed validation. */
  for (int i=0; i<group.size(); ++i) {
    if (pending[i]) group[i].output.accumulate(index,bit,rgba[i]);
  }
  return true;
}

} // namespace blender::ed::sculpt_paint::polypaint_uv_v01
