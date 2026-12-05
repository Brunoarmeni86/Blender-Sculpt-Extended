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
TEST_F(MultiresCustomDataTest, layer_color_resample_has_no_late_descriptor_refusal)
{
  MultiresModifierData mmd{};
  auto *layer=MEM_new<MultiresSculptLayer>("test layer color transaction");
  BLI_addtail(&mmd.sculpt_layers,layer);
  layer->level=2;
  layer->grids_num=2;
  layer->disps=MEM_new_array_zeroed<MDisps>(2,"test layer directory");
  for(int i=0;i<2;++i) {
    layer->disps[i].level=2;
    layer->disps[i].totdisp=9;
  }
  layer->disps[0].disps=MEM_new_array_zeroed<float[3]>(9,"test layer samples");
  layer->disps[0].disps[4][1]=.375f;
  auto *old=layer->disps[0].disps;
  ASSERT_TRUE(multires_layers::polypaint_ensure(mmd,4,2));
  auto &color=mmd.sculpt_color_grids[1];
  color.colors=MEM_new_array_zeroed<float[4]>(81,"test finer color samples");
  color.level=4;
  color.totcolor=80;  // malformed final color grid
  color.colors[40][2]=.625f;
  auto *old_color=color.colors;
  EXPECT_FALSE(multires_layers::resample_all(mmd,3,2));
  EXPECT_EQ(layer->level,2);
  EXPECT_EQ(layer->disps[0].disps,old);
  EXPECT_EQ(layer->disps[0].disps[4][1],.375f);
  EXPECT_EQ(mmd.sculpt_color_level,4);
  EXPECT_EQ(color.colors,old_color);
  color.totcolor=81;
  EXPECT_TRUE(multires_layers::resample_all(mmd,3,2));
  EXPECT_EQ(layer->level,3);
  EXPECT_EQ(mmd.sculpt_color_level,4);
  EXPECT_EQ(color.colors,old_color);
  EXPECT_EQ(color.totcolor,81);
  EXPECT_EQ(color.colors[40][2],.625f);
  multires_layers::clear(mmd);
}
TEST_F(MultiresCustomDataTest, face_set_promotion_preflight_and_uniform_storage)
{
  MultiresModifierData mmd{};
  mmd.sculpt_face_set_level=2;
  mmd.sculpt_face_set_grids_num=2;
  mmd.sculpt_face_set_grids=MEM_new_array<MultiresFaceSetGrid>(2,"test face set directory");
  auto &uniform=mmd.sculpt_face_set_grids[0];
  auto &dense=mmd.sculpt_face_set_grids[1];
  uniform.level=dense.level=2;
  uniform.uniform_id=17;
  dense.totid=9;
  dense.ids=MEM_new_array<int>(9,"test dense face sets");
  for(int i=0;i<9;++i) dense.ids[i]=20+i;
  dense.totid=8;
  auto *original=dense.ids;
  EXPECT_FALSE(multires_layers::faceset_resample_up(mmd,3));
  EXPECT_EQ(uniform.level,2);
  EXPECT_EQ(dense.ids,original);
  EXPECT_EQ(mmd.sculpt_face_set_level,2);
  dense.totid=9;
  ASSERT_TRUE(multires_layers::faceset_master_valid(mmd,2));
  multires_layers::faceset_resample_up_prevalidated(mmd,3);
  EXPECT_EQ(uniform.ids,nullptr);
  EXPECT_EQ(uniform.uniform_id,17);
  EXPECT_EQ(uniform.level,3);
  EXPECT_EQ(dense.totid,25);
  EXPECT_EQ(dense.ids[12],24);
  EXPECT_EQ(dense.ids[24],28);
  auto *promoted=dense.ids;
  EXPECT_TRUE(multires_layers::faceset_resample_up(mmd,2));
  EXPECT_EQ(dense.ids,promoted);
  EXPECT_EQ(mmd.sculpt_face_set_level,3);
  multires_layers::clear(mmd);
}
}  // namespace blender::bke::tests
