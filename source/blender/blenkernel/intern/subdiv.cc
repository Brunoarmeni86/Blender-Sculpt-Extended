/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <memory>
#include <cstdlib>

#include "BKE_subdiv.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BLI_assert.h"

#include "DNA_mesh_types.h"
#include "DNA_modifier_types.h"

#include "BKE_subdiv_modifier.hh"

#include "MEM_guardedalloc.h"

#include "subdiv_converter.hh"

#include "opensubdiv_capi.hh"
#include "opensubdiv_converter_capi.hh"
#ifdef WITH_OPENSUBDIV
#  include "BKE_multires_global_frame_converter_v02.hh"
#  include "opensubdiv_evaluator.hh"
#  include "opensubdiv_topology_refiner.hh"
#endif

namespace blender::bke::subdiv {

/* --------------------------------------------------------------------
 * Module.
 */

void init()
{
  openSubdiv_init();
}

void exit()
{
  openSubdiv_cleanup();
}

/* --------------------------------------------------------------------
 * Conversion helpers.
 */

FVarLinearInterpolation fvar_interpolation_from_uv_smooth(int uv_smooth)
{
  switch (uv_smooth) {
    case SUBSURF_UV_SMOOTH_NONE:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_ALL;
    case SUBSURF_UV_SMOOTH_PRESERVE_CORNERS:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_ONLY;
    case SUBSURF_UV_SMOOTH_PRESERVE_CORNERS_AND_JUNCTIONS:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_AND_JUNCTIONS;
    case SUBSURF_UV_SMOOTH_PRESERVE_CORNERS_JUNCTIONS_AND_CONCAVE:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_JUNCTIONS_AND_CONCAVE;
    case SUBSURF_UV_SMOOTH_PRESERVE_BOUNDARIES:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_BOUNDARIES;
    case SUBSURF_UV_SMOOTH_ALL:
      return SUBDIV_FVAR_LINEAR_INTERPOLATION_NONE;
  }
  BLI_assert_msg(0, "Unknown uv smooth flag");
  return SUBDIV_FVAR_LINEAR_INTERPOLATION_ALL;
}

VtxBoundaryInterpolation vtx_boundary_interpolation_from_subsurf(int boundary_smooth)
{
  switch (boundary_smooth) {
    case SUBSURF_BOUNDARY_SMOOTH_PRESERVE_CORNERS:
      return SUBDIV_VTX_BOUNDARY_EDGE_AND_CORNER;
    case SUBSURF_BOUNDARY_SMOOTH_ALL:
      return SUBDIV_VTX_BOUNDARY_EDGE_ONLY;
  }
  BLI_assert_msg(0, "Unknown boundary smooth flag");
  return SUBDIV_VTX_BOUNDARY_EDGE_ONLY;
}

/* --------------------------------------------------------------------
 * Settings.
 */

bool settings_equal(const Settings *settings_a, const Settings *settings_b)
{
  return (settings_a->is_simple == settings_b->is_simple &&
          settings_a->is_adaptive == settings_b->is_adaptive &&
          settings_a->level == settings_b->level &&
          settings_a->use_creases == settings_b->use_creases &&
          settings_a->vtx_boundary_interpolation == settings_b->vtx_boundary_interpolation &&
          settings_a->fvar_linear_interpolation == settings_b->fvar_linear_interpolation);
}

/* --------------------------------------------------------------------
 * Construction.
 */

/* Creation from scratch. */
#ifdef WITH_OPENSUBDIV
static auto capture_geometry_v02(const Settings &s, const OpenSubdiv_Converter &c)
{
  using namespace multires_global_frame_v02;
  const char *flag = std::getenv("BLENDER_SCULPT_COMMIT_GLOBAL_GEOMETRY_SHADOW_V02");
  if (!flag || std::strcmp(flag, "1") != 0) {
    return std::unique_ptr<const GeometryIdentity>{};
  }
  return capture_converter({s.is_simple, s.is_adaptive, s.use_creases, s.level,
                            int(s.vtx_boundary_interpolation), int(s.fvar_linear_interpolation)}, c);
}
#endif

Subdiv *new_from_converter(const Settings *settings, OpenSubdiv_Converter *converter)
{
#ifdef WITH_OPENSUBDIV
  SubdivStats stats;
  stats_init(&stats);
  stats_begin(&stats, SUBDIV_STATS_TOPOLOGY_REFINER_CREATION_TIME);
  OpenSubdiv_TopologyRefinerSettings topology_refiner_settings;
  topology_refiner_settings.level = settings->level;
  topology_refiner_settings.is_adaptive = settings->is_adaptive;
  std::unique_ptr<opensubdiv::TopologyRefinerImpl> osd_topology_refiner;
  if (converter->getNumVertices(converter) != 0) {
    osd_topology_refiner.reset(opensubdiv::TopologyRefinerImpl::createFromConverter(
        converter, topology_refiner_settings));
  }
  else {
    /* TODO(sergey): Check whether original geometry had any vertices.
     * The thing here is: OpenSubdiv can only deal with faces, but our
     * side of subdiv also deals with loose vertices and edges. */
  }
  Subdiv *subdiv = MEM_new<Subdiv>(__func__);
  subdiv->settings = *settings;
  subdiv->topology_refiner = osd_topology_refiner.release();
  if (subdiv->topology_refiner) {
    subdiv->global_geometry_identity_v02 = capture_geometry_v02(*settings, *converter);
  }
  subdiv->evaluator = nullptr;
  subdiv->displacement_evaluator = nullptr;
  stats_end(&stats, SUBDIV_STATS_TOPOLOGY_REFINER_CREATION_TIME);
  subdiv->stats = stats;
  return subdiv;
#else
  UNUSED_VARS(settings, converter);
  return nullptr;
#endif
}

Subdiv *new_from_mesh(const Settings *settings, const Mesh *mesh)
{
  if (mesh->verts_num == 0) {
    return nullptr;
  }
  OpenSubdiv_Converter converter;
  converter_init_for_mesh(&converter, settings, mesh);
  Subdiv *subdiv = nullptr;
  try {
    subdiv = new_from_converter(settings, &converter);
  }
  catch (...) {
    converter_free(&converter);
    throw;
  }
  converter_free(&converter);
  return subdiv;
}

/* Creation with cached-aware semantic. */

Subdiv *update_from_converter(Subdiv *subdiv,
                              const Settings *settings,
                              OpenSubdiv_Converter *converter)
{
#ifdef WITH_OPENSUBDIV
  sculpt_cold_v01::Scope profile("subdiv.descriptor_update", subdiv);
  /* Check if the existing descriptor can be re-used. */
  const char *reason = "NO_DESCRIPTOR";
  bool can_reuse_subdiv = true;
  if (subdiv != nullptr && subdiv->topology_refiner != nullptr) {
    if (!settings_equal(&subdiv->settings, settings)) {
      reason = "SETTINGS_CHANGED";
      can_reuse_subdiv = false;
    }
    else {
      stats_begin(&subdiv->stats, SUBDIV_STATS_TOPOLOGY_COMPARE);
      can_reuse_subdiv = subdiv->topology_refiner->isEqualToConverter(converter);
      stats_end(&subdiv->stats, SUBDIV_STATS_TOPOLOGY_COMPARE);
      reason = can_reuse_subdiv ? "TOPOLOGY_MATCH" : "TOPOLOGY_CHANGED";
      profile.mark("topology_compare");
    }
  }
  else {
    can_reuse_subdiv = false;
  }
  if (can_reuse_subdiv) {
    if (subdiv->global_geometry_identity_v02) {
      auto current = capture_geometry_v02(*settings, *converter);
      if (!current || !subdiv->global_geometry_identity_v02->exact_match(*current)) {
        subdiv->global_geometry_identity_v02.reset();
        subdiv->invalidate_global_frame_v01();
      }
    }
    sculpt_cold_v01::event("SUBDIV_DESCRIPTOR_DECISION", "route=REUSE reason=%s descriptor=%p",
                          reason, static_cast<void *>(subdiv));
    return subdiv;
  }
  /* Prepare the replacement before releasing the cached descriptor.
   * If allocation throws, its caller still owns the original Subdiv. */
  Subdiv *replacement = new_from_converter(settings, converter);
  profile.mark("create_replacement");
  sculpt_cold_v01::event("SUBDIV_DESCRIPTOR_DECISION",
                        "route=%s reason=%s old=%p new=%p",
                        replacement ? "CREATE" : "FAILED", reason,
                        static_cast<void *>(subdiv), static_cast<void *>(replacement));
  if (subdiv != nullptr) {
    free(subdiv);
  }
  return replacement;
#else
  UNUSED_VARS(subdiv, settings, converter);
  return nullptr;
#endif
}

bool topology_matches_mesh(const Subdiv &subdiv, const Settings &settings, const Mesh &mesh)
{
#ifdef WITH_OPENSUBDIV
  if (subdiv.topology_refiner == nullptr || mesh.verts_num == 0 ||
      !settings_equal(&subdiv.settings, &settings))
  {
    return false;
  }
  OpenSubdiv_Converter converter;
  converter_init_for_mesh(&converter, &settings, &mesh);
  const auto release_converter = [](OpenSubdiv_Converter *value) { converter_free(value); };
  std::unique_ptr<OpenSubdiv_Converter, decltype(release_converter)> owner(
      &converter, release_converter);
  return subdiv.topology_refiner->isEqualToConverter(&converter);
#else
  UNUSED_VARS(subdiv, settings, mesh);
  return false;
#endif
}

Subdiv *update_from_mesh(Subdiv *subdiv, const Settings *settings, const Mesh *mesh)
{
  sculpt_cold_v01::Scope profile("subdiv.converter_update", mesh);
  OpenSubdiv_Converter converter;
  converter_init_for_mesh(&converter, settings, mesh);
  profile.mark("converter_init");
  const auto release_converter = [](OpenSubdiv_Converter *value) { converter_free(value); };
  std::unique_ptr<OpenSubdiv_Converter, decltype(release_converter)> owner(
      &converter, release_converter);
  return update_from_converter(subdiv, settings, &converter);
}

/* S02-B: only CPU descriptors participate. The holder pins immutable
 * prepared assets but never owns the numeric evaluator or the CCG. */
#ifdef WITH_OPENSUBDIV
struct SharedCpuTopologyS02 {
  std::unique_ptr<opensubdiv::TopologyRefinerImpl> refiner;
  std::shared_ptr<const opensubdiv::PreparedEvaluatorAssetsS02> prepared;
};

static Subdiv *cpu_topology_only_descriptor_s02(const Subdiv &source)
{
  Subdiv *result = MEM_new<Subdiv>(__func__);
  result->settings = source.settings;
  result->topology_refiner = source.topology_refiner;
  result->evaluator = nullptr;
  result->displacement_evaluator = nullptr;
  result->shared_cpu_topology_s02 = source.shared_cpu_topology_s02;
  stats_init(&result->stats);
  return result;
}
#endif

Subdiv *retain_cpu_topology_s02(Subdiv &source, const char **r_reason)
{
#ifdef WITH_OPENSUBDIV
  const auto refuse = [&](const char *reason) -> Subdiv * {
    if (r_reason) *r_reason = reason;
    return nullptr;
  };
  if (!source.topology_refiner || !source.evaluator ||
      source.evaluator->type != OPENSUBDIV_EVALUATOR_CPU) {
    return refuse("source_evaluator");
  }
  if (!source.evaluator->prepared_assets) {
    return refuse("prepared_assets_absent");
  }
  if (!source.topology_refiner->topology_refiner || !source.evaluator->patch_table) {
    return refuse("source_patch");
  }
  const auto &far = *source.topology_refiner->topology_refiner;
  /* Narrow experimental admission. Bounds on topology counts are not a
   * byte-accurate memory cap; prepared stencil payload is separately capped. */
  if (far.GetNumLevels() <= 1 || far.GetLevel(0).GetNumFaces() > 4096 ||
      far.GetNumVerticesTotal() > 65536 || far.GetNumFVarChannels() > 4) {
    return refuse("refiner_budget");
  }
  /* Bound patch complexity as well as stencil and refiner counts. This
   * limits retention, not transient factory allocations or total RSS. */
  const auto &patches = *source.evaluator->patch_table;
  int64_t patch_count = 0, control_indices = 0;
  for (int a = 0; a < patches.GetNumPatchArrays(); ++a) {
    const int count = patches.GetNumPatches(a);
    if (count < 0 || count > 65536 - patch_count) {
      return refuse("patch_budget");
    }
    patch_count += count;
    if (count > 0) {
      control_indices += int64_t(count) * patches.GetPatchVertices(a, 0).size();
      if (control_indices > 1048576) {
        return refuse("control_index_budget");
      }
    }
  }
  if (patches.GetNumLocalPoints() > 65536) {
    return refuse("local_point_budget");
  }
  if (!source.shared_cpu_topology_s02) {
    /* Allocate the control block before adopting the raw owning pointer.
     * If allocation fails the original descriptor remains unchanged. */
    auto owner = std::make_shared<SharedCpuTopologyS02>();
    owner->prepared = source.evaluator->prepared_assets;
    owner->refiner.reset(source.topology_refiner);
    source.shared_cpu_topology_s02 = std::move(owner);
  }
  if (source.shared_cpu_topology_s02->refiner.get() != source.topology_refiner ||
      source.shared_cpu_topology_s02->prepared != source.evaluator->prepared_assets) {
    return refuse("asset_identity");
  }
  Subdiv *retained = cpu_topology_only_descriptor_s02(source);
  retained->limit_samples_s08 = std::move(source.limit_samples_s08);
  if (r_reason) *r_reason = "retained";
  return retained;
#else
  UNUSED_VARS(source);
  if (r_reason) *r_reason = "opensubdiv_disabled";
  return nullptr;
#endif
}

Subdiv *new_from_retained_cpu_topology_s02(const Subdiv &retained,
                                          const Settings &settings,
                                          const Mesh &mesh)
{
#ifdef WITH_OPENSUBDIV
  if (!retained.shared_cpu_topology_s02 || retained.evaluator ||
      retained.displacement_evaluator ||
      retained.shared_cpu_topology_s02->refiner.get() != retained.topology_refiner ||
      !retained.shared_cpu_topology_s02->prepared ||
      !topology_matches_mesh(retained, settings, mesh)) {
    return nullptr;
  }
  Subdiv *result = cpu_topology_only_descriptor_s02(retained);
  result->limit_samples_s08 = retained.limit_samples_s08;
  return result;
#else
  UNUSED_VARS(retained, settings, mesh);
  return nullptr;
#endif
}

bool uses_retained_cpu_assets_perf06(const Subdiv &candidate, const Subdiv &retained)
{
#ifdef WITH_OPENSUBDIV
  return &candidate != &retained && retained.shared_cpu_topology_s02 &&
         !retained.evaluator && !retained.displacement_evaluator &&
         candidate.shared_cpu_topology_s02 == retained.shared_cpu_topology_s02 &&
         candidate.topology_refiner == retained.topology_refiner &&
         retained.shared_cpu_topology_s02->refiner.get() == retained.topology_refiner &&
         candidate.evaluator && candidate.evaluator->type == OPENSUBDIV_EVALUATOR_CPU &&
         candidate.evaluator->prepared_assets &&
         candidate.evaluator->prepared_assets == retained.shared_cpu_topology_s02->prepared;
#else
  UNUSED_VARS(candidate, retained);
  return false;
#endif
}

/* Memory release. */

void release_topology(Subdiv &subdiv)
{
  subdiv.global_geometry_identity_v02.reset();
  subdiv.invalidate_global_frame_v01();
#ifdef WITH_OPENSUBDIV
  if (subdiv.shared_cpu_topology_s02) {
    BLI_assert(subdiv.shared_cpu_topology_s02->refiner.get() == subdiv.topology_refiner);
    subdiv.shared_cpu_topology_s02.reset();
  }
  else {
    delete subdiv.topology_refiner;
  }
  subdiv.topology_refiner = nullptr;
#else
  UNUSED_VARS(subdiv);
#endif
}

void free(Subdiv *subdiv)
{
  subdiv->invalidate_global_frame_v01();
#ifdef WITH_OPENSUBDIV
  /* The spare is CPU-only and must be released while its topology is alive,
   * including when the published GPU evaluator is deferred to the draw code. */
  BLI_assert(!subdiv->shape_key_spare_evaluator ||
             subdiv->shape_key_spare_evaluator != subdiv->evaluator);
  delete subdiv->shape_key_spare_evaluator;
  subdiv->shape_key_spare_evaluator = nullptr;
  if (subdiv->evaluator != nullptr) {
    const eOpenSubdivEvaluator evaluator_type = subdiv->evaluator->type;
    if (evaluator_type != OPENSUBDIV_EVALUATOR_CPU) {
      /* Let the draw code do the freeing, to ensure that the OpenGL context is valid. */
      /* Revoke the diagnostic generation before queueing. It must remain
       * visible until the draw thread actually destroys its displacement. */
      displacement_defer_gpu_retirement(*subdiv);
      BKE_subsurf_modifier_free_gpu_cache_cb(subdiv);
      return;
    }
    delete subdiv->evaluator;
  }
  release_topology(*subdiv);
  displacement_detach(subdiv);
  MEM_delete(subdiv);
#else
  UNUSED_VARS(subdiv);
#endif
}

/* --------------------------------------------------------------------
 * Topology helpers.
 */

Span<int> face_ptex_offset_get(Subdiv *subdiv)
{
#ifdef WITH_OPENSUBDIV
  if (!subdiv->cache_.face_ptex_offset.is_empty()) {
    return subdiv->cache_.face_ptex_offset;
  }
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;
  if (topology_refiner == nullptr) {
    return Span<int>();
  }
  const int num_coarse_faces = topology_refiner->base_level().GetNumFaces();
  subdiv->cache_.face_ptex_offset.reinitialize(num_coarse_faces + 1);
  int ptex_offset = 0;
  for (int face_index = 0; face_index < num_coarse_faces; face_index++) {
    const int face_size = topology_refiner->base_level().GetFaceVertices(face_index).size();
    const int num_ptex_faces = face_size == 4 ? 1 : face_size;
    subdiv->cache_.face_ptex_offset[face_index] = ptex_offset;
    ptex_offset += num_ptex_faces;
  }
  subdiv->cache_.face_ptex_offset[num_coarse_faces] = ptex_offset;
  return subdiv->cache_.face_ptex_offset;
#else
  UNUSED_VARS(subdiv);
  return Span<int>();
#endif
}

}  // namespace blender::bke::subdiv
