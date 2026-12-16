/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include <cstring>

namespace blender::bke::multires_subdivide_policy {

/* BC1: Only the explicitly admitted optimization flags default to enabled.
 * Diagnostics, fault injection, experiments and unknown names remain opt-in. */
inline bool flag_enabled(const char *name, const char *value)
{
  if (value != nullptr) {
    return std::strcmp(value, "1") == 0;
  }
  static constexpr const char *default_on[] = {
      "BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01",
      "BLENDER_SCULPT_SUBDIVIDE_ZERO_V01",
      "BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02",
      "BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02",
      "BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03",
      "BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03",
      "BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03",
      "BLENDER_SCULPT_SUBDIVIDE_MASK_SCRATCH_V04",
      "BLENDER_SCULPT_SUBDIVIDE_PREPARE_PARALLEL_V04",
      "BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05",
      "BLENDER_SCULPT_SUBDIVIDE_GRID_OWNER_V06",
      "BLENDER_SCULPT_SUBDIVIDE_LAST_WRITER_V07",
      "BLENDER_SCULPT_SUBDIVIDE_DETAIL_CACHE_V08",
      "BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_XYZ_V08",
      "BLENDER_SCULPT_SUBDIVIDE_DIRECT_TANGENT_V09",
      "BLENDER_SCULPT_SUBDIVIDE_ZERO_SCAN_V10",
      "BLENDER_SCULPT_SUBDIVIDE_SUPPORT_SCRATCH_V10",
  };
  for (const char *candidate : default_on) {
    if (std::strcmp(name, candidate) == 0) {
      return true;
    }
  }
  return false;
}

/* Read the process environment without collapsing empty and absent values. */
bool environment_flag_enabled(const char *name);

}  // namespace blender::bke::multires_subdivide_policy
