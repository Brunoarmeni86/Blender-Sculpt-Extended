/* SPDX-FileCopyrightText: 2024 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "editors/sculpt_paint/mesh/brushes/brushes.hh"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "DNA_brush_types.h"
#include "DNA_mesh_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BKE_mesh.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_subdiv_ccg.hh"

#include "BLI_enumerable_thread_specific.hh"
#include "BLI_math_vector.hh"
#include "BLI_task.hh"

#include "editors/sculpt_paint/mesh/mesh_brush_common.hh"
#include "editors/sculpt_paint/mesh/sculpt_automask.hh"
#include "editors/sculpt_paint/mesh/sculpt_intern.hh"

#include "bmesh.hh"
#ifdef WITH_SCULPT_XPBD_OTHER_BRUSHES_V15
#  include "physics_brush_v15.hh"
#endif

namespace blender::ed::sculpt_paint::brushes {

inline namespace draw_cc {

struct LocalData {
  Vector<float3> positions;
  Vector<float> factors;
  Vector<float> distances;
  Vector<float3> translations;
};

static void calc_faces(const Depsgraph &depsgraph,
                       const Sculpt &sd,
                       const Brush &brush,
                       const float3 &offset,
                       const MeshAttributeData &attribute_data,
                       const Span<float3> vert_normals,
                       const bke::pbvh::MeshNode &node,
                       Object &object,
                       LocalData &tls,
                       const PositionDeformData &position_data)
{
  const SculptSession &ss = *object.runtime->sculpt_session;

  const Span<int> verts = node.verts();

  calc_factors_common_mesh_indexed(depsgraph,
                                   brush,
                                   object,
                                   attribute_data,
                                   position_data.eval,
                                   vert_normals,
                                   node,
                                   tls.factors,
                                   tls.distances);

  tls.translations.resize(verts.size());
  const MutableSpan<float3> translations = tls.translations;
  translations_from_offset_and_factors(offset, tls.factors, translations);

  clip_and_lock_translations(sd, ss, position_data.eval, verts, translations);
  position_data.deform(translations, verts);
}

static void calc_grids(const Depsgraph &depsgraph,
                       const Sculpt &sd,
                       Object &object,
                       const Brush &brush,
                       const float3 &offset,
                       const bke::pbvh::GridsNode &node,
                       LocalData &tls)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;

  const Span<int> grids = node.grids();
  const MutableSpan positions = gather_grids_positions(subdiv_ccg, grids, tls.positions);

  calc_factors_common_grids(depsgraph, brush, object, positions, node, tls.factors, tls.distances);

  tls.translations.resize(positions.size());
  const MutableSpan<float3> translations = tls.translations;
  translations_from_offset_and_factors(offset, tls.factors, translations);

  const char *trace = std::getenv("BLENDER_SCULPT_INFLUENCE_AUDIT03");
  const bool audit = trace && trace[0] == '1' && trace[1] == '\0' &&
                     brush.sculpt_brush_type == SCULPT_BRUSH_TYPE_DRAW;
  const auto nonzero = [&]() {
    int64_t n = 0;
    if (audit) {
      for (const float3 &v : translations) {
        n += std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
             (v[0] != 0.0f || v[1] != 0.0f || v[2] != 0.0f);
      }
    }
    return n;
  };
  const int64_t before_clip = nonzero();
  clip_and_lock_translations(sd, ss, positions, translations);
  const int64_t after_clip = nonzero();
  apply_translations(translations, grids, subdiv_ccg);
  if (audit) {
    int64_t changed = 0, nonfinite = 0;
    for (const int64_t i : positions.index_range()) {
      const int g = grids[i / subdiv_ccg.grid_area];
      const int64_t slot = int64_t(g) * subdiv_ccg.grid_area + i % subdiv_ccg.grid_area;
      const float3 &a = positions[i], &b = subdiv_ccg.positions[slot];
      bool differs = false, finite = true;
      for (int axis = 0; axis < 3; ++axis) {
        differs |= std::memcmp(&a[axis], &b[axis], sizeof(float)) != 0;
        finite &= std::isfinite(a[axis]) && std::isfinite(b[axis]);
      }
      changed += differs;
      nonfinite += !finite;
    }
    std::printf("[AUDIT03_TRANSLATIONS] dab=%d mirror=%d grid=%d "
                "before_clip=%lld after_clip=%lld actual_changed=%lld nonfinite=%lld\n",
                int(ss.cache->iteration_count), int(ss.cache->mirror_symmetry_pass),
                grids.is_empty() ? -1 : grids.first(),
                static_cast<long long>(before_clip), static_cast<long long>(after_clip),
                static_cast<long long>(changed), static_cast<long long>(nonfinite));
  }
}

static void calc_bmesh(const Depsgraph &depsgraph,
                       const Sculpt &sd,
                       Object &object,
                       const Brush &brush,
                       const float3 &offset,
                       bke::pbvh::BMeshNode &node,
                       LocalData &tls)
{
  SculptSession &ss = *object.runtime->sculpt_session;

  const Set<BMVert *, 0> &verts = BKE_pbvh_bmesh_node_unique_verts(&node);
  const MutableSpan positions = gather_bmesh_positions(verts, tls.positions);

  calc_factors_common_bmesh(depsgraph, brush, object, positions, node, tls.factors, tls.distances);

  tls.translations.resize(verts.size());
  const MutableSpan<float3> translations = tls.translations;
  translations_from_offset_and_factors(offset, tls.factors, translations);

  clip_and_lock_translations(sd, ss, positions, translations);
  apply_translations(translations, verts);
}

}  // namespace draw_cc

enum class OffsetBrushKind { Draw, Nudge, Gravity };
static void offset_positions(const Depsgraph &depsgraph,
                             const Sculpt &sd,
                             Object &object,
                             const float3 &offset,
                             const IndexMask &node_mask,
                             [[maybe_unused]] const OffsetBrushKind brush_kind)
{
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Brush &brush = *BKE_paint_brush_for_read(&sd.paint);

#ifdef WITH_SCULPT_XPBD_OTHER_BRUSHES_V15
  if (physics_v15::freeze_if_mode_changed(object,pbvh)) return;

  if (physics_v15::requested() && pbvh.type()==bke::pbvh::Type::Mesh) {
    const Mesh &mesh=*id_cast<Mesh *>(object.data);
    const MeshAttributeData attributes(mesh);
    const PositionDeformData pos(depsgraph,object,true);
    const Span<float3> normals=bke::pbvh::vert_normals_eval(depsgraph,object);
    MutableSpan<bke::pbvh::MeshNode> nodes=pbvh.nodes<bke::pbvh::MeshNode>();
    std::vector<sculpt_physics::NativeBrushTranslation> native;
    Vector<float> factors;
    Vector<float> distances;
    node_mask.foreach_index([&](const int ni) {
      const bke::pbvh::MeshNode &node=nodes[ni];
      const Span<int> verts=node.verts();
      calc_factors_common_mesh_indexed(depsgraph,
                                       brush,
                                       object,
                                       attributes,
                                       pos.eval,
                                       normals,
                                       node,
                                       factors,
                                       distances);
      for (const int j : verts.index_range()) {
        const float factor=factors[j];
        if (!std::isfinite(factor) || factor==0.0f) continue;
        const float3 translation=offset*factor;
        native.push_back({std::size_t(verts[j]),
                          {double(translation.x),
                           double(translation.y),
                           double(translation.z)}});
      }
    });
    const auto physical_kind =
        brush_kind == OffsetBrushKind::Nudge ?
            sculpt_physics::NativeSculptBrushKind::Nudge :
        brush_kind == OffsetBrushKind::Gravity ?
            sculpt_physics::NativeSculptBrushKind::Gravity :
            sculpt_physics::NativeSculptBrushKind::Draw;
    if (physics_v15::try_apply(sd,object,node_mask,pos,physical_kind,native)) {
      return;
    }
  }
#endif

  threading::EnumerableThreadSpecific<LocalData> all_tls;
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Mesh &mesh = *id_cast<Mesh *>(object.data);
      const MeshAttributeData attribute_data(mesh);
      const PositionDeformData position_data(depsgraph, object, true);
      const Span<float3> vert_normals = bke::pbvh::vert_normals_eval(depsgraph, object);
      MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            calc_faces(depsgraph,
                       sd,
                       brush,
                       offset,
                       attribute_data,
                       vert_normals,
                       nodes[i],
                       object,
                       tls,
                       position_data);
            bke::pbvh::update_node_bounds_mesh(position_data.eval, nodes[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
    case bke::pbvh::Type::Grids: {
      SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
      MutableSpan<float3> positions = subdiv_ccg.positions;
      MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            calc_grids(depsgraph, sd, object, brush, offset, nodes[i], tls);
            bke::pbvh::update_node_bounds_grids(subdiv_ccg.grid_area, positions, nodes[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
    case bke::pbvh::Type::BMesh: {
      MutableSpan<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            calc_bmesh(depsgraph, sd, object, brush, offset, nodes[i], tls);
            bke::pbvh::update_node_bounds_bmesh(nodes[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
  }
  pbvh.tag_positions_changed(node_mask);
  pbvh.flush_bounds_to_parents();
}

void do_draw_brush(const Depsgraph &depsgraph,
                   const Sculpt &sd,
                   Object &object,
                   const IndexMask &node_mask)
{
  PRF_scope(ProfileCategory::Editor);
  const SculptSession &ss = *object.runtime->sculpt_session;
  const Brush &brush = *BKE_paint_brush_for_read(&sd.paint);

  const float3 effective_normal = tilt_effective_normal_get(ss, brush);

  const float3 offset = effective_normal * ss.cache->radius * ss.cache->scale *
                        ss.cache->bstrength;

  const char *trace = std::getenv("BLENDER_SCULPT_INFLUENCE_AUDIT03");
  if (trace && trace[0] == '1' && trace[1] == '\0' && ss.subdiv_ccg) {
    const auto &c = *ss.cache;
    std::printf("[AUDIT03_DRAW] dab=%d mirror=%d nodes=%lld radius=%.9g strength=%.9g "
                "location=%.9g,%.9g,%.9g normal=%.9g,%.9g,%.9g offset=%.9g,%.9g,%.9g\n",
                int(c.iteration_count), int(c.mirror_symmetry_pass),
                static_cast<long long>(node_mask.size()), double(c.radius), double(c.bstrength),
                double(c.location_symm[0]), double(c.location_symm[1]), double(c.location_symm[2]),
                double(effective_normal[0]), double(effective_normal[1]), double(effective_normal[2]),
                double(offset[0]), double(offset[1]), double(offset[2]));
  }
  offset_positions(depsgraph, sd, object, offset, node_mask, OffsetBrushKind::Draw);
  if (trace && trace[0] == '1' && trace[1] == '\0' && ss.subdiv_ccg) {
    std::fflush(stdout);
  }
}

void do_nudge_brush(const Depsgraph &depsgraph,
                    const Sculpt &sd,
                    Object &object,
                    const IndexMask &node_mask)
{
  PRF_scope(ProfileCategory::Editor);
  const SculptSession &ss = *object.runtime->sculpt_session;

  const float3 offset = math::cross(
      math::cross(ss.cache->sculpt_normal_symm, ss.cache->grab_delta_symm),
      ss.cache->sculpt_normal_symm);

  offset_positions(depsgraph, sd, object, offset * ss.cache->bstrength, node_mask,
                   OffsetBrushKind::Nudge);
}

void do_gravity_brush(const Depsgraph &depsgraph,
                      const Sculpt &sd,
                      Object &object,
                      const IndexMask &node_mask)
{
  PRF_scope(ProfileCategory::Editor);
  const SculptSession &ss = *object.runtime->sculpt_session;

  const float3 offset = ss.cache->gravity_direction_symm * -ss.cache->radius_squared *
                        ss.cache->scale * sd.gravity_factor;

  offset_positions(depsgraph, sd, object, offset, node_mask, OffsetBrushKind::Gravity);
}

}  // namespace blender::ed::sculpt_paint::brushes
