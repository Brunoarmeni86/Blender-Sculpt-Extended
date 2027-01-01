/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <initializer_list>
#include "testing/testing.h"
#include "multires_subdivide_flag_policy.hh"

namespace blender::bke::multires_subdivide_policy::tests {

TEST(MultiresSubdivideFlagPolicy, T02AReleaseDefaults)
{
  const char *enabled[] = {
      "BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01",
      "BLENDER_SCULPT_SUBDIVIDE_ZERO_V01",
      "BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02",
      "BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02",
      "BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03",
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
  for (const char *name : enabled) {
    EXPECT_TRUE(flag_enabled(name, nullptr)) << name;
    EXPECT_FALSE(flag_enabled(name, "0")) << name;
    EXPECT_FALSE(flag_enabled(name, "")) << name;
  }
  for (const char *name : {"BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03",
                           "BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03"}) {
    EXPECT_FALSE(flag_enabled(name, nullptr)) << name;
    EXPECT_TRUE(flag_enabled(name, "1")) << name;
    EXPECT_FALSE(flag_enabled(name, "01")) << name;
  }
  EXPECT_FALSE(flag_enabled("BLENDER_SCULPT_SUBDIVIDE_PROFILE", nullptr));
  EXPECT_FALSE(flag_enabled("BLENDER_UNKNOWN_FLAG", nullptr));
}
}  // namespace blender::bke::multires_subdivide_policy::tests
