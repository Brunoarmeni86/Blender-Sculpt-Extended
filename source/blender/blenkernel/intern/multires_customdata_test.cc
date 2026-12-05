/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "testing/testing.h"
#include "BKE_customdata.hh"
#include "BKE_gtest_base.hh"
#include "BLI_bitmap.h"
#include "DNA_customdata_types.h"
#include "DNA_meshdata_types.h"
#include "MEM_guardedalloc.h"
namespace blender::bke::tests {
class MultiresCustomDataTest : public BlenderGTestBase {};
TEST_F(MultiresCustomDataTest, independent_displacement_visibility_copy)
{
  CustomData source{}, destination{};
  CustomData_reset(&source);
  CustomData_reset(&destination);
  constexpr int count=4;
  auto *src=static_cast<MDisps *>(CustomData_add_layer(&source,CD_MDISPS,CD_CONSTRUCT,count));
  auto *dst=static_cast<MDisps *>(CustomData_add_layer(&destination,CD_MDISPS,CD_CONSTRUCT,count));
  for (int i=0;i<count;++i) {
    src[i].level=2;
    src[i].totdisp=9;
    if (i&1) {
      src[i].disps=MEM_new_array_zeroed<float[3]>(9,"test displacement");
      src[i].disps[4][1]=.375f;
    }
    if (i&2) {
      src[i].hidden=BLI_BITMAP_NEW(9,"test visibility");
      BLI_BITMAP_ENABLE(src[i].hidden,4);
    }
  }
  CustomData_copy_data(&source,&destination,0,0,count);
  for (int i=0;i<count;++i) {
    EXPECT_EQ(dst[i].level,2);
    EXPECT_EQ(dst[i].totdisp,9);
    EXPECT_EQ(dst[i].disps!=nullptr,bool(i&1));
    EXPECT_EQ(dst[i].hidden!=nullptr,bool(i&2));
    if (dst[i].disps) {
      EXPECT_NE(dst[i].disps,src[i].disps);
      EXPECT_EQ(dst[i].disps[4][1],.375f);
    }
    if (dst[i].hidden) {
      EXPECT_NE(dst[i].hidden,src[i].hidden);
      EXPECT_TRUE(BLI_BITMAP_TEST(dst[i].hidden,4));
      EXPECT_FALSE(BLI_BITMAP_TEST(dst[i].hidden,3));
    }
  }
  CustomData_free(&source);
  /* Destination must still own its independently copied payloads. */
  if (dst[2].hidden) {
    EXPECT_TRUE(BLI_BITMAP_TEST(dst[2].hidden,4));
  }
  if (dst[3].disps) {
    EXPECT_EQ(dst[3].disps[4][1],.375f);
  }
  CustomData_free(&destination);
}
}  // namespace blender::bke::tests
