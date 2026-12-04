/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Research-only native diagnostic: detached, undisplaced CPU limit surface.
 * No active SculptSession, no native write, no L9 dense CCG. */
#include "BKE_customdata.hh"
#include "BKE_gtest_base.hh"
#include "BKE_lib_id.hh"
#include "BKE_multires.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"
#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"
#include "MEM_guardedalloc.h"
#include "GEO_mesh_primitive_cuboid.hh"
#include "testing/testing.h"
#include "BLI_math_geom.h"
#include "vme_stitched_query.hh"
#include <cstring>
#include <memory>
#include <vector>

namespace blender::bke::tests {
namespace {
struct DetachedRawSource {
  subdiv::Subdiv *descriptor;
  vme::Binding id;
  vme::Binding binding() const { return id; }
  bool evaluate(vme::Sample /*sample*/, vme::Ptex p, vme::Raw &out)
  {
    /* VME02-B2 first fixture has no displacement or paint mask. The
     * independent CCG reference uses the same native scalar limit API,
     * but its own coordinate mapping, descriptor and dense build. */
    const float3 co = subdiv::eval_limit_point(descriptor, int(p.patch), p.uf(), p.vf());
    out = {{co[0], co[1], co[2]}, 0.0f};
    return true;
  }
};

bool same_bits(float a, float b)
{
  return std::memcmp(&a, &b, sizeof(float)) == 0;
}
}  // namespace

class VmeRawNativeTest : public BlenderGTestBase {};

TEST_F(VmeRawNativeTest, detached_limit_surface_tile)
{
  const auto free_mesh = [](Mesh *mesh) { BKE_id_free(nullptr, mesh); };
  std::unique_ptr<Mesh, decltype(free_mesh)> mesh(
      geometry::create_cuboid_mesh(float3(1.0f, 1.0f, 1.0f), 3, 3, 3), free_mesh);
  ASSERT_NE(mesh, nullptr);
  subdiv::Settings settings{};
  settings.is_simple = false;
  settings.is_adaptive = true;
  settings.level = 4;
  settings.use_creases = true;
  settings.vtx_boundary_interpolation = subdiv::SUBDIV_VTX_BOUNDARY_EDGE_AND_CORNER;
  settings.fvar_linear_interpolation = subdiv::SUBDIV_FVAR_LINEAR_INTERPOLATION_BOUNDARIES;

  using Descriptor = std::unique_ptr<subdiv::Subdiv, decltype(&subdiv::free)>;
  const auto make_evaluator = [&]() {
    Descriptor desc(subdiv::new_from_mesh(&settings, mesh.get()), subdiv::free);
    if (desc && !subdiv::eval_begin_from_mesh(
                    desc.get(), mesh.get(), subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
    {
      desc.reset();
    }
    return desc;
  };
  auto reference_descriptor = make_evaluator();
  ASSERT_NE(reference_descriptor, nullptr);
  /* L5 is a bounded dense reference only. BKE_subdiv_to_ccg consumes
   * the descriptor, even on failure. No displacement => scalar limit
   * positions, no displaced-normal/stitch route. */
  const SubdivToCCGSettings ccg_settings{33, false, false};
  auto reference = BKE_subdiv_to_ccg(
      *reference_descriptor.release(), ccg_settings, *mesh, nullptr);
  ASSERT_NE(reference, nullptr);
  ASSERT_EQ(reference->level, 5);
  ASSERT_EQ(reference->grid_size, 17);
  ASSERT_GT(reference->grids_num, 0);
  ASSERT_TRUE(reference->masks.is_empty());
  ASSERT_TRUE(reference->normals.is_empty());

  auto detached = make_evaluator();
  ASSERT_NE(detached, nullptr);
  std::vector<unsigned> face_sizes;
  for (const int face : mesh->faces().index_range()) {
    face_sizes.push_back(unsigned(mesh->faces()[face].size()));
  }
  const auto map = vme::FaceMap::make(face_sizes);
  ASSERT_TRUE(map.has_value());
  const Span<int> native_offsets = subdiv::face_ptex_offset_get(detached.get());
  ASSERT_EQ(native_offsets.size(), mesh->faces_num + 1);
  ASSERT_EQ(map->patches(), vme::U64(native_offsets.last()));
  ASSERT_EQ(map->grids(), vme::U64(reference->grids_num));

  const auto low = vme::Layout::make(map->grids(), 5, 8);
  ASSERT_TRUE(low.has_value());
  ASSERT_EQ(low->count(), vme::U64(reference->positions.size()));
  DetachedRawSource source{detached.get(), {1, 2, 3, 4, 5, 6, 7, 5}};
  const auto never_cancel = []() { return false; };
  const vme::Budget low_budget{81, 81 * sizeof(vme::Raw)};
  vme::U64 compared = 0;
  /* Independent native reference: compare all L5 tiles, including
   * duplicated tile boundaries. Deliberately do not use VME ptex to
   * produce the dense reference. */
  for (vme::U64 grid = 0; grid < low->grids(); ++grid) {
    for (unsigned ty = 0; ty < low->axis(); ++ty) {
      for (unsigned tx = 0; tx < low->axis(); ++tx) {
        const vme::Tile tile{grid, tx, ty};
        const auto result = vme::query_raw_tile(
            *low, *map, tile, source.id, low_budget, source, never_cancel);
        ASSERT_EQ(result.status, vme::Status::ok);
        const auto rect = low->rect(tile);
        ASSERT_TRUE(rect.has_value());
        std::size_t i = 0;
        for (unsigned y = rect->y0; y <= rect->y1; ++y) {
          for (unsigned x = rect->x0; x <= rect->x1; ++x) {
            const int64_t index = int64_t(grid) * 17 * 17 + int64_t(y) * 17 + x;
            ASSERT_LT(i, result.values.size());
            const float3 &co = reference->positions[index];
            for (int c = 0; c < 3; ++c) {
              ASSERT_TRUE(same_bits(co[c], result.values[i].position[c]))
                  << "grid=" << grid << " x=" << x << " y=" << y << " axis=" << c;
            }
            ASSERT_TRUE(same_bits(result.values[i].mask, 0.0f));
            ++i;
            ++compared;
          }
        }
        ASSERT_EQ(i, result.values.size());
      }
    }
  }
  ASSERT_GT(compared, 0u);

  /* Native L9 parametric samples, no L9 CCG build or allocation.
   * Shared dyadic points are independently compared to L5. */
  const auto high = vme::Layout::make(map->grids(), 9, 32);
  ASSERT_TRUE(high.has_value());
  source.id.level = 9;
  const auto tile = vme::Tile{0, 3, 4};
  const auto high_result = vme::query_raw_tile(
      *high, *map, tile, source.id, {1089, 1089 * sizeof(vme::Raw)}, source, never_cancel);
  ASSERT_EQ(high_result.status, vme::Status::ok);
  ASSERT_EQ(high_result.calls, 1089u);
  ASSERT_EQ(high_result.values.size(), 1089u);
  unsigned shared = 0;
  for (unsigned y = 0; y <= 32; y += 16) {
    for (unsigned x = 0; x <= 32; x += 16) {
      const auto &raw = high_result.values[y * 33 + x];
      const float3 &co = reference->positions[((128 + y) / 16) * 17 + (96 + x) / 16];
      for (int c = 0; c < 3; ++c) {
        ASSERT_TRUE(same_bits(co[c], raw.position[c]));
      }
      ++shared;
    }
  }
  ASSERT_EQ(shared, 9u);
  /* Destruction order: detached evaluator and reference CCG are both
   * destroyed before the private coarse mesh. */
}
namespace {
constexpr int MasterLevel = 9;
constexpr int MasterSide = 257;
constexpr int MasterArea = MasterSide * MasterSide;

float fixture_displacement(const int grid, const int x, const int y, const int axis)
{
  const int value = ((grid * 13 + x * 3 + y * 5 + axis * 7) % 31) - 15;
  return float(value) / float(4096 * (axis + 1));
}
float fixture_mask(const int grid, const int x, const int y)
{
  return float((grid + x + 3 * y) % 9) / 8.0f;
}

struct DetachedDisplacedSource {
  subdiv::Subdiv *descriptor;
  SubdivCCGMaskEvaluator *mask;
  vme::Binding id;
  vme::Binding binding() const { return id; }
  bool evaluate(vme::Sample /*sample*/, vme::Ptex p, vme::Raw &out)
  {
    const float u = p.uf(), v = p.vf();
    const float3 co = subdiv::eval_final_point(descriptor, int(p.patch), u, v);
    out = {{co[0], co[1], co[2]}, mask->eval_mask(mask, int(p.patch), u, v)};
    return true;
  }
};

struct ScopedMask {
  SubdivCCGMaskEvaluator evaluator{};
  bool ready = false;
  explicit ScopedMask(const Mesh &mesh)
      : ready(BKE_subdiv_ccg_mask_init_from_paint(&evaluator, &mesh)) {}
  ~ScopedMask()
  {
    if (ready) {
      evaluator.free(&evaluator);
    }
  }
  ScopedMask(const ScopedMask &) = delete;
  ScopedMask &operator=(const ScopedMask &) = delete;
};
} // namespace

TEST_F(VmeRawNativeTest, detached_vector_displacement_and_mask)
{
  const auto free_mesh = [](Mesh *mesh) { BKE_id_free(nullptr, mesh); };
  std::unique_ptr<Mesh, decltype(free_mesh)> mesh(
      geometry::create_cuboid_mesh(float3(1.0f, 1.0f, 1.0f), 2, 2, 2), free_mesh);
  ASSERT_NE(mesh, nullptr);
  ASSERT_GT(mesh->corners_num, 0);
  /* Cap the only dense high-resolution allocation (native test master),
   * not a dense evaluated L9 surface. */
  ASSERT_LE(mesh->corners_num, 32);
  ASSERT_FALSE(CustomData_has_layer(&mesh->corner_data, CD_MDISPS));
  ASSERT_FALSE(CustomData_has_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
  auto *disps = static_cast<MDisps *>(CustomData_add_layer(
      &mesh->corner_data, CD_MDISPS, CD_SET_DEFAULT, mesh->corners_num));
  auto *masks = static_cast<GridPaintMask *>(CustomData_add_layer(
      &mesh->corner_data, CD_GRID_PAINT_MASK, CD_SET_DEFAULT, mesh->corners_num));
  ASSERT_NE(disps, nullptr);
  ASSERT_NE(masks, nullptr);
  for (int g = 0; g < mesh->corners_num; ++g) {
    disps[g].level = MasterLevel;
    disps[g].totdisp = MasterArea;
    disps[g].disps = MEM_new_array_uninitialized<float[3]>(MasterArea, "VME test disps");
    masks[g].level = MasterLevel;
    masks[g].data = MEM_new_array_uninitialized<float>(MasterArea, "VME test mask");
    ASSERT_NE(disps[g].disps, nullptr);
    ASSERT_NE(masks[g].data, nullptr);
    for (int y = 0; y < MasterSide; ++y) {
      for (int x = 0; x < MasterSide; ++x) {
        const int i = y * MasterSide + x;
        for (int c = 0; c < 3; ++c) {
          disps[g].disps[i][c] = fixture_displacement(g, x, y, c);
        }
        masks[g].data[i] = fixture_mask(g, x, y);
      }
    }
  }

  MultiresModifierData mmd{};
  mmd.totlvl = mmd.sculptlvl = mmd.lvl = mmd.renderlvl = MasterLevel;
  ASSERT_TRUE(mmd.sculpt_layers.is_empty());
  ASSERT_FALSE(mmd.sculpt_displacement_enabled);
  ASSERT_FALSE(mmd.sculpt_shrinkwrap_enabled);
  subdiv::Settings settings{};
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  using Descriptor = std::unique_ptr<subdiv::Subdiv, decltype(&subdiv::free)>;
  const auto make_evaluator = [&](const bool shadow) {
    Descriptor desc(subdiv::new_from_mesh(&settings, mesh.get()), subdiv::free);
    if (!desc) {
      return desc;
    }
    if (shadow) {
      if (!subdiv::displacement_attach_native_shadow(
              desc.get(), mesh.get(), &mmd, disps, mesh->corners_num))
      {
        desc.reset();
        return desc;
      }
    }
    else {
      subdiv::displacement_attach_from_multires(desc.get(), mesh.get(), &mmd);
    }
    if (!desc->displacement_evaluator ||
        !subdiv::eval_begin_from_mesh(desc.get(), mesh.get(), subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
    {
      desc.reset();
    }
    return desc;
  };
  ScopedMask reference_mask(*mesh);
  ScopedMask regional_mask(*mesh);
  ASSERT_TRUE(reference_mask.ready);
  ASSERT_TRUE(regional_mask.ready);

  /* Raw native oracle: need_normal=false causes recalc_normals to return
   * before stitching. Keep this deliberately separate from final CCG. */
  auto raw_descriptor = make_evaluator(false);
  ASSERT_NE(raw_descriptor, nullptr);
  const SubdivToCCGSettings raw_settings{33, false, true};
  auto raw_reference = BKE_subdiv_to_ccg(
      *raw_descriptor.release(), raw_settings, *mesh, &reference_mask.evaluator);
  ASSERT_NE(raw_reference, nullptr);
  ASSERT_EQ(raw_reference->level, 5);
  ASSERT_TRUE(raw_reference->normals.is_empty());
  ASSERT_EQ(raw_reference->masks.size(), raw_reference->positions.size());

  auto detached = make_evaluator(true);
  ASSERT_NE(detached, nullptr);
  std::vector<unsigned> face_sizes;
  for (const int face : mesh->faces().index_range()) {
    face_sizes.push_back(unsigned(mesh->faces()[face].size()));
  }
  const auto map = vme::FaceMap::make(face_sizes);
  ASSERT_TRUE(map.has_value());
  const auto low = vme::Layout::make(map->grids(), 5, 8);
  const auto high = vme::Layout::make(map->grids(), 9, 32);
  ASSERT_TRUE(low.has_value());
  ASSERT_TRUE(high.has_value());
  ASSERT_EQ(low->count(), vme::U64(raw_reference->positions.size()));
  ASSERT_EQ(map->grids(), vme::U64(mesh->corners_num));

  DetachedDisplacedSource source{detached.get(), &regional_mask.evaluator, {1,2,3,4,5,6,7,5}};
  const auto never_cancel = []() { return false; };
  unsigned fully_masked = 0, partially_masked = 0, unmasked = 0, nonzero_displacement = 0;
  vme::U64 compared = 0;
  for (vme::U64 g = 0; g < low->grids(); ++g) {
    for (unsigned ty = 0; ty < low->axis(); ++ty) {
      for (unsigned tx = 0; tx < low->axis(); ++tx) {
        const vme::Tile tile{g,tx,ty};
        const auto result = vme::query_raw_tile(
            *low,*map,tile,source.id,{81,81*sizeof(vme::Raw)},source,never_cancel);
        ASSERT_EQ(result.status, vme::Status::ok);
        const auto r = *low->rect(tile);
        std::size_t k = 0;
        for (unsigned y = r.y0; y <= r.y1; ++y) {
          for (unsigned x = r.x0; x <= r.x1; ++x, ++k) {
            const auto idx = int64_t(*low->index({g,x,y}));
            const auto &value = result.values[k];
            const float3 &co = raw_reference->positions[idx];
            for (int c = 0; c < 3; ++c) {
              ASSERT_TRUE(same_bits(co[c], value.position[c]))
                  << "grid=" << g << " x=" << x << " y=" << y << " axis=" << c;
            }
            ASSERT_TRUE(same_bits(raw_reference->masks[idx], value.mask));
            fully_masked += value.mask == 1.0f;
            unmasked += value.mask == 0.0f;
            partially_masked += value.mask > 0.0f && value.mask < 1.0f;
            const auto p = *map->ptex(*low,{g,x,y});
            const float3 limit = subdiv::eval_limit_point(detached.get(), int(p.patch), p.uf(), p.vf());
            nonzero_displacement += !same_bits(limit[0],co[0]) ||
                                    !same_bits(limit[1],co[1]) || !same_bits(limit[2],co[2]);
            ++compared;
          }
        }
        ASSERT_EQ(k, result.values.size());
      }
    }
  }
  ASSERT_GT(fully_masked, 0u);
  ASSERT_GT(partially_masked, 0u);
  ASSERT_GT(unmasked, 0u);
  ASSERT_GT(nonzero_displacement, 0u);

  /* Evaluate three tiles at genuine master L9, without high-level CCG arrays.
   * Compare common dyadic points to L5. */
  source.id.level = 9;
  for (const vme::Tile tile : {vme::Tile{0,3,4}, vme::Tile{0,0,0}, vme::Tile{0,7,7}}) {
    const auto result = vme::query_raw_tile(
        *high,*map,tile,source.id,{1089,1089*sizeof(vme::Raw)},source,never_cancel);
    ASSERT_EQ(result.status, vme::Status::ok);
    ASSERT_EQ(result.calls, 1089u);
    ASSERT_EQ(result.values.size(), 1089u);
    for (unsigned y = 0; y <= 32; y += 16) {
      for (unsigned x = 0; x <= 32; x += 16) {
        const auto idx = int64_t(*low->index({tile.grid,(tile.x*32+x)/16,(tile.y*32+y)/16}));
        const auto &value = result.values[y*33+x];
        for (int c = 0; c < 3; ++c) {
          ASSERT_TRUE(same_bits(raw_reference->positions[idx][c],value.position[c]));
        }
        ASSERT_TRUE(same_bits(raw_reference->masks[idx],value.mask));
      }
    }
  }

  /* Full native L5 CCG is a separate stage (normals and stitching).
   * Interior positions and masks must remain exact; boundary parity
   * with a regional stitch implementation is a later gate. */
  auto full_descriptor = make_evaluator(false);
  ASSERT_NE(full_descriptor, nullptr);
  const SubdivToCCGSettings full_settings{33,true,true};
  auto full_reference = BKE_subdiv_to_ccg(
      *full_descriptor.release(),full_settings,*mesh,&reference_mask.evaluator);
  ASSERT_NE(full_reference, nullptr);
  ASSERT_EQ(full_reference->positions.size(),raw_reference->positions.size());
  ASSERT_EQ(full_reference->masks.size(),raw_reference->masks.size());
  ASSERT_EQ(full_reference->normals.size(),full_reference->positions.size());
  unsigned changed_boundary = 0;
  for (vme::U64 i = 0; i < low->count(); ++i) {
    const auto s = *low->sample(i);
    const auto k = int64_t(i);
    bool different = !same_bits(full_reference->masks[k],raw_reference->masks[k]);
    for (int c = 0; c < 3; ++c) {
      different |= !same_bits(full_reference->positions[k][c],raw_reference->positions[k][c]);
    }
    if (s.x > 0 && s.y > 0 && s.x < low->cells() && s.y < low->cells()) {
      ASSERT_FALSE(different);
    }
    else {
      changed_boundary += different;
    }
  }
  ASSERT_GT(changed_boundary, 0u);

  /* Build only coarse topology, not high-resolution boundary arrays.
   * The independent dense CCG uses OpenSubdiv's native incidence ordering.
   * If mesh versus refiner ordering changes, exact comparison must fail;
   * do not sort away a difference in accumulation order. */
  std::vector<std::vector<vme::Corner>> coarse_faces;
  std::unordered_map<vme::U64,std::array<vme::U64,2>> coarse_edges;
  for (int e = 0; e < mesh->edges_num; ++e) {
    const int2 vertices = mesh->edges()[e];
    ASSERT_GE(vertices[0],0);
    ASSERT_GE(vertices[1],0);
    coarse_edges.emplace(vme::U64(e),
                         std::array<vme::U64,2>{vme::U64(vertices[0]),vme::U64(vertices[1])});
  }
  for (const int face : mesh->faces().index_range()) {
    std::vector<vme::Corner> row;
    for (const int corner : mesh->faces()[face]) {
      const int vert = mesh->corner_verts()[corner];
      const int edge = mesh->corner_edges()[corner];
      ASSERT_GE(vert,0);
      ASSERT_GE(edge,0);
      row.push_back({vme::U64(vert),vme::U64(edge)});
    }
    coarse_faces.push_back(std::move(row));
  }
  const auto topology = vme::StitchTopology::make(coarse_faces,coarse_edges);
  ASSERT_TRUE(topology.has_value());
  ASSERT_EQ(topology->grids(),low->grids());
  const auto native_normal = [](const vme::Vec3 &a,const vme::Vec3 &b,
                               const vme::Vec3 &c,const vme::Vec3 &d) {
    vme::Vec3 out{};
    normal_quad_v3(out.data(),a.data(),b.data(),c.data(),d.data());
    return out;
  };

  /* Compare full displaced initial-build stage, including stitched
   * position, normal, mask and all seams. Separate raw descriptor. */
  source.id.level = 5;
  vme::U64 stitched_compared = 0;
  for (vme::U64 g = 0; g < low->grids(); ++g) {
    for (unsigned ty = 0; ty < low->axis(); ++ty) {
      for (unsigned tx = 0; tx < low->axis(); ++tx) {
        const vme::Tile tile{g,tx,ty};
        const auto result = vme::query_stitched_tile(
            *low,*map,*topology,tile,source.id,{4096,12000,81*sizeof(vme::Surface)},
            source,native_normal,never_cancel);
        ASSERT_EQ(result.status,vme::Status::ok);
        const auto r = *low->rect(tile);
        std::size_t k = 0;
        for (unsigned y = r.y0; y <= r.y1; ++y) {
          for (unsigned x = r.x0; x <= r.x1; ++x,++k) {
            ASSERT_LT(k,result.values.size());
            const int64_t i = int64_t(*low->index({g,x,y}));
            for (int c = 0; c < 3; ++c) {
              ASSERT_TRUE(same_bits(full_reference->positions[i][c],result.values[k].position[c]))
                  << "position grid=" << g << " x=" << x << " y=" << y << " axis=" << c;
              ASSERT_TRUE(same_bits(full_reference->normals[i][c],result.values[k].normal[c]))
                  << "normal grid=" << g << " x=" << x << " y=" << y << " axis=" << c;
            }
            ASSERT_TRUE(same_bits(full_reference->masks[i],result.values[k].mask))
                << "mask grid=" << g << " x=" << x << " y=" << y;
            ++stitched_compared;
          }
        }
        ASSERT_EQ(k,result.values.size());
      }
    }
  }
  ASSERT_GT(stitched_compared,0u);
  /* L9 normals are level-dependent: do NOT compare to L5 normals.
   * Exercise interior + center + coarse vertex at L9 under fixed local
   * budgets, verify repeat requests exact and one-sample raw parity
   * where no stitching applies. A full dense L9 oracle is not allocated. */
  source.id.level = 9;
  for (const vme::Tile tile : {vme::Tile{0,3,4},vme::Tile{0,0,0},vme::Tile{0,7,7}}) {
    const vme::StitchBudget budget{8192,24000,1089*sizeof(vme::Surface)};
    const auto a = vme::query_stitched_tile(
        *high,*map,*topology,tile,source.id,budget,source,native_normal,never_cancel);
    const auto b = vme::query_stitched_tile(
        *high,*map,*topology,tile,source.id,budget,source,native_normal,never_cancel);
    ASSERT_EQ(a.status,vme::Status::ok);
    ASSERT_EQ(b.status,vme::Status::ok);
    ASSERT_EQ(a.values.size(),1089u);
    ASSERT_EQ(a.values.size(),b.values.size());
    ASSERT_EQ(a.raw_calls,b.raw_calls);
    ASSERT_EQ(a.cache_entries,b.cache_entries);
    for (std::size_t k = 0; k < a.values.size(); ++k) {
      for (int c = 0; c < 3; ++c) {
        ASSERT_TRUE(same_bits(a.values[k].position[c],b.values[k].position[c]));
        ASSERT_TRUE(same_bits(a.values[k].normal[c],b.values[k].normal[c]));
      }
      ASSERT_TRUE(same_bits(a.values[k].mask,b.values[k].mask));
    }
    if (tile.x == 3 && tile.y == 4) {
      ASSERT_EQ(a.raw_calls,1225u);
      const auto raw = vme::query_raw_tile(
          *high,*map,tile,source.id,{1089,1089*sizeof(vme::Raw)},source,never_cancel);
      ASSERT_EQ(raw.status,vme::Status::ok);
      for (std::size_t k = 0; k < a.values.size(); ++k) {
        for (int c = 0; c < 3; ++c) {
          ASSERT_TRUE(same_bits(a.values[k].position[c],raw.values[k].position[c]));
        }
        ASSERT_TRUE(same_bits(a.values[k].mask,raw.values[k].mask));
      }
    }
  }
  /* Verify every persistent master sample, not just touched tiles. */
  ASSERT_EQ(CustomData_get_layer(&mesh->corner_data,CD_MDISPS), disps);
  ASSERT_EQ(CustomData_get_layer(&mesh->corner_data,CD_GRID_PAINT_MASK), masks);
  for (int g = 0; g < mesh->corners_num; ++g) {
    ASSERT_EQ(disps[g].level, MasterLevel);
    ASSERT_EQ(disps[g].totdisp, MasterArea);
    ASSERT_EQ(masks[g].level, unsigned(MasterLevel));
    ASSERT_EQ(disps[g].hidden, nullptr);
    for (int y = 0; y < MasterSide; ++y) {
      for (int x = 0; x < MasterSide; ++x) {
        const int k = y*MasterSide+x;
        for (int c = 0; c < 3; ++c) {
          ASSERT_TRUE(same_bits(disps[g].disps[k][c],fixture_displacement(g,x,y,c)));
        }
        ASSERT_TRUE(same_bits(masks[g].data[k],fixture_mask(g,x,y)));
      }
    }
  }
  ASSERT_GT(compared,0u);
  /* All CCGs and evaluator callbacks are destroyed before the mesh and mmd. */
}
}  // namespace blender::bke::tests
