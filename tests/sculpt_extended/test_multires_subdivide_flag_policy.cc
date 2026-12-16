/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "../../source/blender/blenkernel/intern/multires_subdivide_flag_policy.hh"

#include <cstdio>

int main()
{
  using blender::bke::multires_subdivide_policy::flag_enabled;
  const char *default_on[] = {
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
  const char *default_off[] = {
      "BLENDER_SCULPT_SUBDIVIDE_PROFILE",
      "BLENDER_SCULPT_SUBDIVIDE_TRACE_AUDIT17",
      "BLENDER_SCULPT_SUBDIVIDE_ZERO_SCAN_VERIFY_V10",
      "BLENDER_SCULPT_SUBDIVIDE_DETAIL_VERIFY_V08",
      "BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_PROBE_V08",
      "BLENDER_SCULPT_SUBDIVIDE_FAIL_EVALUATOR_ALLOC",
      "BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED",
      "BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT",
      "BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED",
      "BLENDER_SCULPT_SUBDIVIDE_COMPACT",
      "BLENDER_SUBCORR_HIGH_PILOT",
      "BLENDER_SUBCORR_B43_SOLVE_PROBE",
      "BLENDER_SCULPT_SUBDIVIDE_UNKNOWN",
  };
  const char *disabled_values[] = {"", "0", "00", "01", "10", "true", "1 ", " 1", "x"};
  int checks = 0;
  const auto check = [&](const char *name, const char *value, bool expected) {
    ++checks;
    if (flag_enabled(name, value) != expected) {
      std::fprintf(stderr, "Unexpected flag: %s value=%s\n", name, value ? value : "(unset)");
      return false;
    }
    return true;
  };
  for (const char *name : default_on) {
    if (!check(name, nullptr, true) || !check(name, "1", true)) {
      return 1;
    }
    for (const char *value : disabled_values) {
      if (!check(name, value, false)) {
        return 1;
      }
    }
  }
  for (const char *name : default_off) {
    if (!check(name, nullptr, false) || !check(name, "1", true)) {
      return 1;
    }
    for (const char *value : disabled_values) {
      if (!check(name, value, false)) {
        return 1;
      }
    }
  }
  std::printf("BC1 policy: %d checks passed\n", checks);
  return 0;
}
