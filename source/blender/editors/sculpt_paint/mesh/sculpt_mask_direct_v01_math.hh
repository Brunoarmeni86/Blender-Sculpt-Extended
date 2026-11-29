/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
namespace blender::ed::sculpt_paint::mask_direct_v01 {
inline float apply(const float value, const float factor, const float strength)
{
  const float current = strength > 0.0f ? 1.0f - value : value;
  return std::clamp(value + factor * current * strength, 0.0f, 1.0f);
}
} // namespace blender::ed::sculpt_paint::mask_direct_v01
