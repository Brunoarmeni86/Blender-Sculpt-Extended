/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Research-only native diagnostic: detached, undisplaced CPU limit surface.
 * No active SculptSession, no native write, no L9 dense CCG. */
#include "BKE_gtest_base.hh"
#include "BKE_lib_id.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"
#include "DNA_mesh_types.h"
#include "GEO_mesh_primitive_cuboid.hh"
#include "testing/testing.h"
#include "vme_raw_query.hh"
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
}  // namespace blender::bke::tests
