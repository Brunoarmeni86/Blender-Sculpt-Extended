/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "testing/testing.h"
#include "BKE_customdata.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BLI_listbase.h"
#include "DNA_modifier_types.h"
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
TEST_F(MultiresCustomDataTest, sparse_layer_resample_preserves_independent_payloads)
{
  MultiresModifierData mmd{};
  auto *layer=MEM_new<MultiresSculptLayer>("test sparse layer");
  BLI_addtail(&mmd.sculpt_layers,layer);
  layer->level=2;
  layer->grids_num=4;
  layer->disps=MEM_new_array_zeroed<MDisps>(4,"test sparse grids");
  for(int i=0;i<4;++i) {
    MDisps &grid=layer->disps[i];
    grid.level=2;
    grid.totdisp=9;
    if(i&1) {
      grid.disps=MEM_new_array_zeroed<float[3]>(9,"test dense grid");
      for(int y=0;y<3;++y) for(int x=0;x<3;++x) grid.disps[y*3+x][0]=float(x+y*2);
    }
    if(i&2) {
      grid.hidden=BLI_BITMAP_NEW(9,"test independent visibility");
      BLI_BITMAP_ENABLE(grid.hidden,4);
    }
  }
  /* Malformed last descriptor must not allow earlier grids to change. */
  layer->disps[3].totdisp=8;
  EXPECT_FALSE(multires_layers::resample_all(mmd,3,4));
  EXPECT_EQ(layer->level,2);
  EXPECT_EQ(layer->disps[0].totdisp,9);
  layer->disps[3].totdisp=9;
  const bool ok=multires_layers::resample_all(mmd,3,4);
  EXPECT_TRUE(ok);
  if(ok) {
    EXPECT_EQ(layer->level,3);
    for(int i=0;i<4;++i) {
      const MDisps &grid=layer->disps[i];
      EXPECT_EQ(grid.level,3);
      EXPECT_EQ(grid.totdisp,25);
      EXPECT_EQ(grid.disps!=nullptr,bool(i&1));
      EXPECT_EQ(grid.hidden!=nullptr,bool(i&2));
      if(grid.disps) {
        EXPECT_FLOAT_EQ(grid.disps[0][0],0.0f);
        EXPECT_FLOAT_EQ(grid.disps[12][0],3.0f);
        EXPECT_FLOAT_EQ(grid.disps[24][0],6.0f);
        EXPECT_FLOAT_EQ(grid.disps[6][0],1.5f);
      }
      if(grid.hidden) {
        EXPECT_TRUE(BLI_BITMAP_TEST(grid.hidden,12));
        EXPECT_FALSE(BLI_BITMAP_TEST(grid.hidden,0));
      }
    }
  }
  multires_layers::clear(mmd);
}
}  // namespace blender::bke::tests
