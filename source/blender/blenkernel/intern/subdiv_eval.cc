/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <cstdio>

#include "BKE_attribute.hh"
#include "BKE_subdiv_eval.hh"

#include "BLI_array_utils.hh"
#include "BLI_math_vector.h"
#include "BLI_math_vector.hh"
#include "BLI_task.h"

#include "BKE_customdata.hh"
#include "BKE_mesh.hh"
#include "BKE_subdiv.hh"
#include "BKE_multires_weighted_low_stable01.hh"
#include "BKE_multires_fp32_low_shadow.hh"
#include <limits>
#include "BKE_sculpt_cold_start_profile.hh"

#include "MEM_guardedalloc.h"

#include "opensubdiv_evaluator_capi.hh"
#ifdef WITH_OPENSUBDIV
#  include "opensubdiv_evaluator.hh"
#  include "opensubdiv_topology_refiner.hh"
#endif

/* --------------------------------------------------------------------
 * Helper functions.
 */

namespace blender::bke::subdiv {

#ifdef WITH_OPENSUBDIV

static eOpenSubdivEvaluator opensubdiv_evaluator_from_subdiv_evaluator_type(
    eSubdivEvaluatorType evaluator_type)
{
  switch (evaluator_type) {
    case SUBDIV_EVALUATOR_TYPE_CPU: {
      return OPENSUBDIV_EVALUATOR_CPU;
    }
    case SUBDIV_EVALUATOR_TYPE_GPU: {
      return OPENSUBDIV_EVALUATOR_GPU;
    }
  }
  BLI_assert_msg(0, "Unknown evaluator type");
  return OPENSUBDIV_EVALUATOR_CPU;
}

#endif

/* --------------------------------------------------------------------
 * Main subdivision evaluation.
 */

bool eval_begin(Subdiv *subdiv,
                eSubdivEvaluatorType evaluator_type,
                OpenSubdiv_EvaluatorCache *evaluator_cache,
                const OpenSubdiv_EvaluatorSettings *settings)
{
#ifdef WITH_OPENSUBDIV
  sculpt_cold_v01::Scope profile("subdiv.evaluator_begin", subdiv);
  stats_reset(&subdiv->stats, SUBDIV_STATS_EVALUATOR_CREATE);
  if (subdiv->shared_cpu_topology_s02 &&
      evaluator_type != SUBDIV_EVALUATOR_TYPE_CPU) {
    return false;
  }
  if (subdiv->topology_refiner == nullptr) {
    /* Happens on input mesh with just loose geometry,
     * or when OpenSubdiv is disabled */
    return false;
  }
  subdiv->invalidate_global_frame_v01();
  if (subdiv->evaluator == nullptr) {
    eOpenSubdivEvaluator opensubdiv_evaluator_type =
        opensubdiv_evaluator_from_subdiv_evaluator_type(evaluator_type);
    stats_begin(&subdiv->stats, SUBDIV_STATS_EVALUATOR_CREATE);
    subdiv->evaluator = openSubdiv_createEvaluatorFromTopologyRefiner(
        subdiv->topology_refiner, opensubdiv_evaluator_type, evaluator_cache,
        subdiv->request_prepared_cpu_assets_s02);
    stats_end(&subdiv->stats, SUBDIV_STATS_EVALUATOR_CREATE);
    profile.mark("create_evaluator");
    if (subdiv->evaluator == nullptr) {
      return false;
    }
  }
  else {
    /* TODO(sergey): Check for topology change. */
    profile.mark("existing_evaluator");
  }
  subdiv->evaluator->eval_output->setSettings(settings);
  profile.mark("settings");
  eval_init_displacement(subdiv);
  profile.mark("displacement_init");
  return true;
#else
  UNUSED_VARS(subdiv, evaluator_type, evaluator_cache, settings);
  return false;
#endif
}

#ifdef WITH_OPENSUBDIV

static std::unique_ptr<const multires_global_frame_v02::CageSnapshot> set_coarse_positions(Subdiv *subdiv,
                                 const Span<float3> positions,
                                 const IndexMask &verts_no_face)
{
  OpenSubdiv_Evaluator *evaluator = subdiv->evaluator;
  const char *flag = std::getenv("BLENDER_SCULPT_COMMIT_GLOBAL_CAGE_SHADOW_V02");
  const bool capture = flag && std::strcmp(flag, "1") == 0 &&
                       evaluator->type == OPENSUBDIV_EVALUATOR_CPU;
  const auto snapshot = [&](Span<float3> packed) {
    return capture ? multires_global_frame_v02::CageSnapshot::capture(
                         reinterpret_cast<const float *>(packed.data()), packed.size()) :
                     nullptr;
  };
  if (verts_no_face.is_empty()) {
    auto staged = snapshot(positions);
    evaluator->eval_output->setCoarsePositions(
        reinterpret_cast<const float *>(positions.data()), 0, positions.size());
    return staged;
  }
  Array<float3> used_vert_positions(positions.size() - verts_no_face.size());
  IndexMaskMemory memory;
  const IndexMask verts = verts_no_face.complement(positions.index_range(), memory);
  array_utils::gather(positions, verts, used_vert_positions.as_mutable_span());
  auto staged = snapshot(used_vert_positions.as_span());
  evaluator->eval_output->setCoarsePositions(
      reinterpret_cast<const float *>(used_vert_positions.data()), 0, used_vert_positions.size());
  return staged;
}

/* Context which is used to fill face varying data in parallel. */
struct FaceVaryingDataFromUVContext {
  opensubdiv::TopologyRefinerImpl *topology_refiner;
  const Mesh *mesh;
  OffsetIndices<int> faces;
  Span<float2> uv_map;
  float (*buffer)[2];
  int layer_index;
};

static void set_face_varying_data_from_uv_task(void *__restrict userdata,
                                               const int face_index,
                                               const TaskParallelTLS *__restrict /*tls*/)
{
  FaceVaryingDataFromUVContext *ctx = static_cast<FaceVaryingDataFromUVContext *>(userdata);
  opensubdiv::TopologyRefinerImpl *topology_refiner = ctx->topology_refiner;
  const int layer_index = ctx->layer_index;
  const Span<float2> face_uvs = ctx->uv_map.slice(ctx->faces[face_index]);

  /* TODO(sergey): OpenSubdiv's C-API converter can change winding of
   * loops of a face, need to watch for that, to prevent wrong UVs assigned.
   */
  const OpenSubdiv::Vtr::ConstIndexArray uv_indices =
      topology_refiner->base_level().GetFaceFVarValues(face_index, layer_index);
  for (int i = 0; i < uv_indices.size(); i++) {
    copy_v2_v2(ctx->buffer[uv_indices[i]], face_uvs[i]);
  }
}

static bool set_face_varying_data_from_uv(Subdiv *subdiv,
                                          const Mesh *mesh,
                                          const Span<float2> uv_map,
                                          const int layer_index,
                                          std::vector<float> *staged_uv = nullptr)
{
  opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;
  OpenSubdiv_Evaluator *evaluator = subdiv->evaluator;
  const int num_faces = topology_refiner->base_level().GetNumFaces();

  const int num_fvar_values = topology_refiner->base_level().GetNumFVarValues(layer_index);
  if (num_fvar_values == 0) {
    return num_faces == 0;
  }
  if (num_fvar_values < 0) {
    return false;
  }
  /* Use a temporary buffer so we do not upload UVs one at a time to the GPU. */
  /* Staged layers own their storage; legacy paths retain the original allocation. */
  if (staged_uv) {
    staged_uv->resize(size_t(num_fvar_values) * 2);
  }
  float (*buffer)[2] = staged_uv ? nullptr :
                           MEM_new_array_uninitialized<float[2]>(size_t(num_fvar_values), __func__);

  FaceVaryingDataFromUVContext ctx;
  ctx.topology_refiner = topology_refiner;
  ctx.layer_index = layer_index;
  ctx.uv_map = uv_map;
  ctx.mesh = mesh;
  ctx.faces = mesh->faces();
  ctx.buffer = buffer;

  TaskParallelSettings parallel_range_settings;
  BLI_parallel_range_settings_defaults(&parallel_range_settings);
  parallel_range_settings.min_iter_per_thread = 1;

  /* FIX12: shared face-varying indices may be written by multiple faces.
   * Preserve the canonical ascending-face last-writer order when requested. */
  const char *serial_uv = std::getenv("BLENDER_MULTIRES_BAKE_SERIAL_UV_UPLOAD_FIX12");
  const char *owner_uv = std::getenv("BLENDER_MULTIRES_BAKE_UV_OWNER_FIX14");
  if (staged_uv || (!owner_uv || (owner_uv[0] == '1' && owner_uv[1] == '\0'))) {
    /* Select the same last corner as FIX12, then gather each index exactly once. */
    std::vector<int> owners(size_t(num_fvar_values), -1);
    bool valid = num_faces == ctx.faces.size() && uv_map.size() == mesh->corners_num;
    const Span<int> corner_verts = mesh->corner_verts();
    size_t shared_conflicts = 0;
    for (int face = 0; valid && face < num_faces; ++face) {
      const auto indices = topology_refiner->base_level().GetFaceFVarValues(face, layer_index);
      const auto vertices = topology_refiner->base_level().GetFaceVertices(face);
      const IndexRange corners = ctx.faces[face];
      if (indices.size() != corners.size() || vertices.size() != corners.size()) {
        valid = false;
        break;
      }
      for (int i = 0; i < indices.size(); ++i) {
        const int index = indices[i];
        if (index < 0 || index >= num_fvar_values) {
          valid = false;
          break;
        }
        const int corner = int(corners.start()) + i;
        if (corner < 0 || corner >= uv_map.size() ||
            vertices[i] != corner_verts[corner] ||
            !std::isfinite(uv_map[corner].x) || !std::isfinite(uv_map[corner].y)) {
          valid = false;
          break;
        }
        const int previous = owners[index];
        if (previous >= 0 &&
            (uv_map[previous].x != uv_map[corner].x || uv_map[previous].y != uv_map[corner].y)) {
          ++shared_conflicts;
        }
        owners[index] = corner;
      }
    }
    valid = valid && std::all_of(owners.begin(), owners.end(), [&](const int corner) {
      return corner >= 0 && corner < uv_map.size();
    });
    if (valid) {
      if (shared_conflicts != 0) {
        std::fprintf(stderr, "FIX14_UV_SHARED_CONFLICT layer=%d count=%zu\n",
                     layer_index, shared_conflicts);
      }
      struct GatherContext {
        const std::vector<int> *owners;
        Span<float2> uv;
        float (*buffer)[2];
        float *staged;
      } gather{&owners, uv_map, buffer, staged_uv ? staged_uv->data() : nullptr};
      const auto gather_one = [](void *data, const int index, const TaskParallelTLS *) {
            const auto &g = *static_cast<GatherContext *>(data);
            const float2 value = g.uv[(*g.owners)[index]];
            if (g.staged) {
              g.staged[size_t(index) * 2] = value.x;
              g.staged[size_t(index) * 2 + 1] = value.y;
            }
            else {
              copy_v2_v2(g.buffer[index], value);
            }
          };
      /* FIX16-A: avoid scheduling tiny independent UV gathers. Keep owner selection
       * and floating-point copies identical to FIX14. */
      const char *adaptive = std::getenv("BLENDER_MULTIRES_BAKE_UV_ADAPTIVE_FIX16");
      const bool adaptive_enabled = adaptive && adaptive[0] == '1' && adaptive[1] == '\0';
      if (adaptive_enabled && num_fvar_values <= 4096) {
        for (int index = 0; index < num_fvar_values; ++index) {
          gather_one(&gather, index, nullptr);
        }
      }
      else {
        TaskParallelSettings gather_settings = parallel_range_settings;
        if (adaptive_enabled) {
          gather_settings.min_iter_per_thread = 1024;
        }
        BLI_task_parallel_range(0, num_fvar_values, &gather, gather_one, &gather_settings);
      }
    }
    else {
      std::fprintf(stderr, "FIX14_UV_OWNER_INVALID layer=%d\n", layer_index);
      if (!staged_uv) {
        MEM_delete(buffer);
      }
      return false;
    }
  }
  else if (!serial_uv || (serial_uv[0] == '1' && serial_uv[1] == '\0')) {
    for (int face_index = 0; face_index < num_faces; ++face_index) {
      set_face_varying_data_from_uv_task(&ctx, face_index, nullptr);
    }
  }
  else {
    BLI_task_parallel_range(
        0, num_faces, &ctx, set_face_varying_data_from_uv_task, &parallel_range_settings);
  }

  const char *verify_uv = std::getenv("BLENDER_MULTIRES_BAKE_UV_VERIFY_FIX14");
  if (staged_uv && verify_uv && verify_uv[0] == '1' && verify_uv[1] == '\0') {
    float (*reference)[2] = MEM_new_array_uninitialized<float[2]>(
        size_t(num_fvar_values), __func__);
    ctx.buffer = reference;
    for (int face = 0; face < num_faces; ++face) {
      set_face_varying_data_from_uv_task(&ctx, face, nullptr);
    }
    const bool equal = std::memcmp(reference, staged_uv->data(),
                                   size_t(num_fvar_values) * 2 * sizeof(float)) == 0;
    MEM_delete(reference);
    std::fprintf(stderr, "FIX14_UV_VERIFY layer=%d values=%d result=%s\n",
                 layer_index, num_fvar_values, equal ? "PASS" : "FAIL");
    if (!equal) {
      return false;
    }
  }
  if (!staged_uv) {
    evaluator->eval_output->setFaceVaryingData(layer_index, &buffer[0][0], 0, num_fvar_values);
    MEM_delete(buffer);
  }
  return true;
}

static void set_vert_data_from_orco(Subdiv *subdiv, const Mesh *mesh)
{
  const float (*orco)[3] = static_cast<const float (*)[3]>(
      CustomData_get_layer(&mesh->vert_data, CD_ORCO));
  const float (*cloth_orco)[3] = static_cast<const float (*)[3]>(
      CustomData_get_layer(&mesh->vert_data, CD_CLOTH_ORCO));

  if (orco || cloth_orco) {
    opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;
    OpenSubdiv_Evaluator *evaluator = subdiv->evaluator;
    const int num_verts = topology_refiner->base_level().GetNumVertices();

    if (orco && cloth_orco) {
      /* Set one by one if have both. */
      for (int i = 0; i < num_verts; i++) {
        float data[6];
        copy_v3_v3(data, orco[i]);
        copy_v3_v3(data + 3, cloth_orco[i]);
        evaluator->eval_output->setVertexData(data, i, 1);
      }
    }
    else {
      /* Faster single call if we have either. */
      if (orco) {
        evaluator->eval_output->setVertexData(orco[0], 0, num_verts);
      }
      else if (cloth_orco) {
        evaluator->eval_output->setVertexData(cloth_orco[0], 0, num_verts);
      }
    }
  }
}

static void get_mesh_evaluator_settings(OpenSubdiv_EvaluatorSettings *settings, const Mesh *mesh)
{
  settings->num_vertex_data = (CustomData_has_layer(&mesh->vert_data, CD_ORCO) ? 3 : 0) +
                              (CustomData_has_layer(&mesh->vert_data, CD_CLOTH_ORCO) ? 3 : 0);
}

#endif

bool eval_begin_from_mesh(Subdiv *subdiv,
                          const Mesh *mesh,
                          eSubdivEvaluatorType evaluator_type,
                          const Span<float3> coarse_vert_positions,
                          OpenSubdiv_EvaluatorCache *evaluator_cache)
{
#ifdef WITH_OPENSUBDIV
  OpenSubdiv_EvaluatorSettings settings = {0};
  get_mesh_evaluator_settings(&settings, mesh);
  if (!eval_begin(subdiv, evaluator_type, evaluator_cache, &settings)) {
    return false;
  }
  return eval_refine_from_mesh(subdiv, mesh, coarse_vert_positions);
#else
  UNUSED_VARS(subdiv, mesh, coarse_vert_positions, evaluator_type, evaluator_cache);
  return false;
#endif
}

bool eval_refine_from_mesh(Subdiv *subdiv,
                           const Mesh *mesh,
                           const Span<float3> coarse_vert_positions)
{
#ifdef WITH_OPENSUBDIV
  if (subdiv->evaluator == nullptr) {
    /* NOTE: This situation is supposed to be handled by begin(). */
    BLI_assert_msg(0, "Is not supposed to happen");
    return false;
  }
  sculpt_cold_v01::Scope profile("subdiv.evaluator_refine", subdiv);
  /* Validate every UV layer before modifying evaluator inputs. */
  const AttributeAccessor attributes = mesh->attributes();
  VectorSet<StringRefNull> uv_map_names = mesh->uv_map_names();
  const char *owner_uv = std::getenv("BLENDER_MULTIRES_BAKE_UV_OWNER_FIX14");
  const bool stage_uv = !owner_uv || (owner_uv[0] == '1' && owner_uv[1] == '\0');
  std::vector<std::vector<float>> staged_layers;
  if (stage_uv) {
    staged_layers.resize(size_t(uv_map_names.size()));
    for (const int i : uv_map_names.index_range()) {
      const auto attr = attributes.lookup<float2>(uv_map_names[i], bke::AttrDomain::Corner);
      if (!attr) {
        return false;
      }
      const VArraySpan uv_map = *attr;
      /* Qualification-only fault, before any evaluator input is modified. */
      const char *fault = std::getenv("BLENDER_MULTIRES_BAKE_UV_FAULT_FIX14");
      if (fault && std::strcmp(fault, "second_layer") == 0 && i == 1) {
        std::fprintf(stderr, "FIX14_UV_FAULT second_layer rejected\n");
        return false;
      }
      if (!set_face_varying_data_from_uv(subdiv, mesh, uv_map, i, &staged_layers[i])) {
        return false;
      }
    }
  }
  subdiv->invalidate_global_frame_v01();
  /* Set coordinates of base mesh vertices. */
  auto staged_cage = set_coarse_positions(subdiv,
                       coarse_vert_positions.is_empty() ? mesh->vert_positions() :
                                                          coarse_vert_positions,
                       mesh->verts_no_face());
  profile.mark("coarse_positions");

  /* Set face-varying data to UV maps. */
  for (const int i : uv_map_names.index_range()) {
    if (stage_uv) {
      auto &values = staged_layers[i];
      if (!values.empty()) {
        subdiv->evaluator->eval_output->setFaceVaryingData(
            i, values.data(), 0, int(values.size() / 2));
      }
      std::vector<float>().swap(values);
    }
    else {
      const VArraySpan uv_map = *attributes.lookup<float2>(uv_map_names[i], bke::AttrDomain::Corner);
      if (!set_face_varying_data_from_uv(subdiv, mesh, uv_map, i)) {
        return false;
      }
    }
  }
  profile.mark("face_varying_uv");
  /* Set vertex data to orco. */
  set_vert_data_from_orco(subdiv, mesh);
  profile.mark("orco");
  /* Update evaluator to the new coarse geometry. */
  stats_begin(&subdiv->stats, SUBDIV_STATS_EVALUATOR_REFINE);
  subdiv->evaluator->eval_output->refine();
  stats_end(&subdiv->stats, SUBDIV_STATS_EVALUATOR_REFINE);
  profile.mark("numeric_refine");
  subdiv->global_frame_revision.refined();
  if (subdiv->global_frame_revision.ready) {
    subdiv->global_cage_snapshot_v02 = std::move(staged_cage);
  }
  return true;
#else
  UNUSED_VARS(subdiv, mesh, coarse_vert_positions);
  return false;
#endif
}

void eval_init_displacement(Subdiv *subdiv)
{
  /* Protect acquisition of the callback as well as Multires initialization.
   * Only the diagnostic boundary is joined; sample evaluation remains
   * outside this lock and relies on the caller's evaluator lifetime. */
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  if (subdiv->displacement_evaluator == nullptr) {
    return;
  }
  if (subdiv->displacement_evaluator->initialize == nullptr) {
    return;
  }
  subdiv->displacement_evaluator->initialize(subdiv->displacement_evaluator);
}

/* --------------------------------------------------------------------
 * Single point queries.
 */

float3 eval_limit_point(Subdiv *subdiv, const int ptex_face_index, const float u, const float v)
{
#ifdef WITH_OPENSUBDIV
  float3 r_P;
  subdiv->evaluator->eval_output->evaluateLimit(ptex_face_index, u, v, r_P, nullptr, nullptr);
  return r_P;
#else
  UNUSED_VARS(subdiv, ptex_face_index, u, v);
  return {0.0f, 0.0f, 0.0f};
#endif
}

void eval_limit_point_and_derivatives(Subdiv *subdiv,
                                      const int ptex_face_index,
                                      const float u,
                                      const float v,
                                      float3 &r_P,
                                      float3 &r_dPdu,
                                      float3 &r_dPdv)
{
#ifdef WITH_OPENSUBDIV
  subdiv->evaluator->eval_output->evaluateLimit(ptex_face_index, u, v, r_P, r_dPdu, r_dPdv);

  /* NOTE: In a very rare occasions derivatives are evaluated to zeros or are exactly equal.
   * This happens, for example, in single vertex on Suzannne's nose (where two quads have 2 common
   * edges).
   *
   * This makes tangent space displacement (such as multi-resolution) impossible to be used in
   * those vertices, so those needs to be addressed in one way or another.
   *
   * Simplest thing to do: step inside of the face a little bit, where there is known patch at
   * which there must be proper derivatives. This might break continuity of normals, but is better
   * that giving totally unusable derivatives. */

  if ((math::is_zero(r_dPdu) || math::is_zero(r_dPdv)) || math::is_equal(r_dPdu, r_dPdv)) {
    subdiv->evaluator->eval_output->evaluateLimit(
        ptex_face_index, u * 0.999f + 0.0005f, v * 0.999f + 0.0005f, r_P, r_dPdu, r_dPdv);
  }
#else
  UNUSED_VARS(subdiv, ptex_face_index, u, v, r_P, r_dPdu, r_dPdv);
#endif
}

void eval_limit_point_and_normal(Subdiv *subdiv,
                                 const int ptex_face_index,
                                 const float u,
                                 const float v,
                                 float3 &r_P,
                                 float3 &r_N)
{
  float3 dPdu;
  float3 dPdv;
  eval_limit_point_and_derivatives(subdiv, ptex_face_index, u, v, r_P, dPdu, dPdv);
  r_N = math::normalize(math::cross(dPdu, dPdv));
}

void eval_vert_data(
    Subdiv *subdiv, const int ptex_face_index, const float u, const float v, float r_vert_data[])
{
#ifdef WITH_OPENSUBDIV
  subdiv->evaluator->eval_output->evaluateVertexData(ptex_face_index, u, v, r_vert_data);
#else
  UNUSED_VARS(subdiv, ptex_face_index, u, v, r_vert_data);
#endif
}

void eval_face_varying(Subdiv *subdiv,
                       const int face_varying_channel,
                       const int ptex_face_index,
                       const float u,
                       const float v,
                       float2 &r_face_varying)
{
#ifdef WITH_OPENSUBDIV
  subdiv->evaluator->eval_output->evaluateFaceVarying(
      face_varying_channel, ptex_face_index, u, v, r_face_varying);
#else
  UNUSED_VARS(subdiv, ptex_face_index, face_varying_channel, u, v, r_face_varying);
#endif
}

void eval_displacement(Subdiv *subdiv,
                       const int ptex_face_index,
                       const float u,
                       const float v,
                       const float3 &dPdu,
                       const float3 &dPdv,
                       float3 &r_D)
{
  if (subdiv->displacement_evaluator == nullptr) {
    r_D = float3(0.0f);
    return;
  }
  subdiv->displacement_evaluator->eval_displacement(
      subdiv->displacement_evaluator, ptex_face_index, u, v, dPdu, dPdv, r_D);
}

/* Shared exact native accumulation, before final float32 rounding.
 * No modification of evaluator bindings or record order. */
static bool eval_bound_multires_residual_impl(
    Subdiv *subdiv, int ptex_face_index, float u, float v,
    std::array<double, 3> &residual,
    multires_fp32_compensated::LowPointShadow *shadow)
{
  residual = {};
  if (!subdiv) return false;
  if (subdiv->rc2_bound_residuals.is_empty()) return true;
  /* One sparse lookup per raw PTEX sample. No reader census or tangent
   * response evaluation on a face without bound terms. Process layers
   * in stack order and native readers in their existing order. */
  const auto &records = subdiv->rc2_bound_residuals;
  const auto &ranges = subdiv->rc2_bound_residual_ranges;
  auto *range = std::lower_bound(ranges.begin(), ranges.end(), ptex_face_index,
      [](const MultiresBoundResidualRange &r, int ptex) { return r.ptex < ptex; });
  bool valid = subdiv->rc2_bound_residual_area > 0 && !ranges.is_empty();
  while (valid && range != ranges.end() && range->ptex == ptex_face_index) {
    if (range->begin < 0 || range->end <= range->begin || range->end > records.size()) {
      valid = false;
      break;
    }
    const auto *first = records.begin() + range->begin;
    const auto *last = records.begin() + range->end;
    std::array<uint64_t, 4> readers{};
    int count = 0;
    valid = displacement_raw_read_slots_rc2(
        *subdiv, first->directory, ptex_face_index, u, v, readers, count);
    for (int j = 0; valid && j < count; ++j) {
      const uint64_t slot = readers[j];
      const auto *entry = std::lower_bound(first, last, slot,
          [](const MultiresBoundResidual &r, uint64_t key) { return r.slot < key; });
      if (entry == last || entry->slot != slot) continue;
      for (int axis = 0; axis < 3; ++axis) {
        if (entry->low[axis] == 0.0f) continue;
        float3 response;
        if (!displacement_raw_layer_response_stable01(
                *subdiv, first->directory, ptex_face_index, u, v,
                int(slot / subdiv->rc2_bound_residual_area),
                int(slot % subdiv->rc2_bound_residual_area), axis, response)) {
          valid = false;
          break;
        }
        for (int a = 0; a < 3; ++a)
          residual[a] += double(response[a]) * double(entry->low[axis]);
        if (shadow) shadow->add_response(response, entry->low[axis]);
      }
    }
    ++range;
  }
  return valid;
}

bool eval_bound_multires_residual_rc2(Subdiv *subdiv,
                                     int ptex_face_index,
                                     float u,
                                     float v,
                                     std::array<double, 3> &residual)
{
  return eval_bound_multires_residual_impl(subdiv, ptex_face_index, u, v, residual, nullptr);
}

float3 eval_final_point(Subdiv *subdiv, const int ptex_face_index, const float u, const float v)
{
  float3 r_P;
  if (subdiv->displacement_evaluator) {
    float3 dPdu;
    float3 dPdv;
    float3 D;
    eval_limit_point_and_derivatives(subdiv, ptex_face_index, u, v, r_P, dPdu, dPdv);
    eval_displacement(subdiv, ptex_face_index, u, v, dPdu, dPdv, D);
    const float3 limit = r_P;
    r_P += D;
    if (!subdiv->rc2_tangent_low_shadow.is_empty()) {
      /* Independently map every native raw reader, not just target PTEX keys.
       * The low term is transformed/averaged using the native linear
       * response of each contributing writer, in double accumulation.
       * Preserve the original rounded displacement high path. */
      std::array<uint64_t, 4> readers{};
      int count = 0;
      const auto &entries = subdiv->rc2_tangent_low_shadow;
      auto *audit = subdiv->rc2_fp32_low_audit;
      multires_fp32_compensated::LowPointShadow point_shadow;
      bool valid = subdiv->rc2_tangent_low_area > 0 &&
          displacement_raw_read_slots_rc2(*subdiv, subdiv->rc2_tangent_low_directory,
                                          ptex_face_index, u, v, readers, count);
      std::array<double, 3> residual{};
      for (int j = 0; valid && j < count; ++j) {
        const uint64_t slot = readers[j];
        const auto *entry = std::lower_bound(entries.begin(), entries.end(), slot,
            [](const auto &a, uint64_t key) { return a.slot < key; });
        if (entry == entries.end() || entry->slot != slot) continue;
        for (int axis = 0; axis < 3; ++axis) {
          if (entry->low[axis] == 0.0f) continue;
          float3 response;
          if (!displacement_raw_layer_response_stable01(
                  *subdiv, subdiv->rc2_tangent_low_directory, ptex_face_index, u, v,
                  int(slot / subdiv->rc2_tangent_low_area),
                  int(slot % subdiv->rc2_tangent_low_area), axis, response)) {
            valid = false;
            break;
          }
          for (int a = 0; a < 3; ++a) residual[a] += double(response[a]) * double(entry->low[axis]);
          if (audit) point_shadow.add_response(response, entry->low[axis]);
        }
      }
      if (!valid) {
        if (audit) audit->invalid_reference();
        return float3(std::numeric_limits<float>::quiet_NaN());
      }
      for (int a = 0; a < 3; ++a) {
        if (residual[a] != 0.0) r_P[a] = float((double(limit[a]) + double(D[a])) + residual[a]);
      }
      if (audit) audit->observe(point_shadow, limit, D, r_P);
    }
    if (!subdiv->rc2_bound_residuals.is_empty()) {
      std::array<double, 3> residual{};
      auto *audit = subdiv->rc2_fp32_low_audit;
      multires_fp32_compensated::LowPointShadow point_shadow;
      if (!eval_bound_multires_residual_impl(
              subdiv, ptex_face_index, u, v, residual, audit ? &point_shadow : nullptr)) {
        if (audit) audit->invalid_reference();
        return float3(std::numeric_limits<float>::quiet_NaN());
      }
      for (int a = 0; a < 3; ++a) {
        if (residual[a] != 0.0) r_P[a] = float((double(limit[a]) + double(D[a])) + residual[a]);
      }
      if (audit) audit->observe(point_shadow, limit, D, r_P);
    }
    if (!subdiv->rc2_raw_position_shadow.is_empty()) {
      const auto &entries = subdiv->rc2_raw_position_shadow;
      const MultiresRawPositionCorrection key{ptex_face_index, u, v, {}, {}};
      const auto *entry = std::lower_bound(entries.begin(), entries.end(), key,
          [](const auto &a, const auto &b) { return a.key_less(b); });
      if (entry != entries.end() && !key.key_less(*entry)) {
        bool matches = true;
        for (int axis = 0; axis < 3; ++axis) {
          const float actual = r_P[axis], expected = entry->expected[axis];
          matches &= std::memcmp(&actual, &expected, sizeof(float)) == 0;
        }
        if (matches) {
          for (int axis = 0; axis < 3; ++axis) {
            if (entry->weighted_low_strength != 0.0f) {
              r_P[axis] = multires_corrections::weighted_low_sum(
                  limit[axis], D[axis], entry->delta[axis], entry->weighted_low_strength);
            }
            else if (entry->delta[axis] != 0.0f) {
              r_P[axis] += entry->delta[axis];
            }
          }
        }
      }
    }
  }
  else {
    r_P = eval_limit_point(subdiv, ptex_face_index, u, v);
  }
  return r_P;
}

}  // namespace blender::bke::subdiv
