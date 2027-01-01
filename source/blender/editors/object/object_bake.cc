/* SPDX-FileCopyrightText: 2004 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edobj
 */

#include <algorithm>
#include <cstdint>
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <cstdio>
#include <cstring>
#include <utility>

#include "MEM_guardedalloc.h"

#include "DNA_image_types.h"
#include "DNA_layer_types.h"
#include "DNA_material_types.h"
#include "DNA_mesh_types.h"
#include "DNA_node_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_screen_types.h"

#include "BLI_listbase.h"
#include "BLI_set.hh"
#include "BLI_span.hh"
#include "BLI_utildefines.h"
#include "BLI_vector.hh"

#include "BKE_attribute.hh"
#include "BKE_context.hh"
#include "BKE_customdata.hh"
#include "BKE_global.hh"
#include "BKE_image.hh"
#include "BKE_modifier.hh"
#include "BKE_lib_id.hh"
#include "BKE_main.hh"
#include "BKE_material.hh"
#include "BKE_mesh.hh"
#include "BKE_node_legacy_types.hh"
#include "BKE_node.hh"
#include "BKE_library.hh"
#include "DEG_depsgraph.hh"
#include "BKE_mesh_runtime.hh"
#include "BKE_multires.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_report.hh"
#include "BKE_scene.hh"
#include "BKE_screen.hh"

#include <atomic>

#include "RE_multires_bake.h"
#include "RE_pipeline.h"

#include "IMB_imbuf.hh"
#include "IMB_imbuf_types.hh"

#include "UI_interface_icons.hh"
#include "UI_resources.hh"
#include "UI_interface_layout.hh"
#include "RNA_access.hh"
#include "RNA_define.hh"

#include "WM_api.hh"
#include "WM_types.hh"

#include "DEG_depsgraph_query.hh"

#include "ED_screen.hh"
#include "ED_sculpt.hh"
#include "ED_uvedit.hh"

#include "object_intern.hh"

namespace blender::ed::object {

static Image *bake_object_image_get(Object &object, const int mat_nr)
{
  Image *image = nullptr;
  ED_object_get_active_image(&object, mat_nr + 1, &image, nullptr, nullptr, nullptr);
  return image;
}

static Vector<Image *> bake_object_image_get_array(Object &object)
{
  Vector<Image *> images;
  images.reserve(object.totcol);
  for (int i = 0; i < object.totcol; i++) {
    images.append(bake_object_image_get(object, i));
  }
  return images;
}

/* ****************** multires BAKING ********************** */

/* holder of per-object data needed for bake job
 * needed to make job totally thread-safe */
struct BakeCageDeleter {
  void operator()(Mesh *mesh) const
  {
    if (mesh) {
      BKE_id_free(nullptr, mesh);
    }
  }
};
using OwnedBakeCage = std::unique_ptr<Mesh, BakeCageDeleter>;
struct PreparedBakeDeleter {
  void operator()(MultiresBakePrepared *prepared) const
  {
    RE_multires_bake_prepared_free(prepared);
  }
};
using OwnedPreparedBake = std::unique_ptr<MultiresBakePrepared, PreparedBakeDeleter>;

struct MultiresBakerJobData {
  MultiresBakerJobData *next = nullptr, *prev = nullptr;

  /* Material aligned image array (for per-face bake image). */
  Vector<Image *> ob_image;

  /* Base mesh at the input of the multiresolution modifier. */
  Mesh *base_mesh = nullptr;
  OwnedBakeCage owned_cage;
  OwnedPreparedBake prepared;
  Set<Image *> retained_images;

  /* Multi-resolution modifier which is being baked. */
  MultiresModifierData *multires_modifier = nullptr;
  float4x4 texture_mapping_matrix = float4x4::identity();

  Set<Image *> images;
};

/* data passing to multires-baker job */
struct MultiresBakeJob {
  Scene *scene = nullptr;
  ListBaseT<MultiresBakerJobData> data{};
  wmWindowManager *locked_wm = nullptr;
  /** Clear the images before baking */
  bool bake_clear;
  /** Margin size in pixels. */
  int bake_margin;
  /** margin type */
  char bake_margin_type;
  /** mode of baking (displacement, normals, AO) */
  eBakeType type;
  eBakeSpace displacement_space;
  /** Use low-resolution mesh when baking displacement maps */
  bool use_low_resolution_mesh;
};

static bool multiresbake_check(bContext *C, wmOperator *op, const bool check_active_images = true)
{
  Scene *scene = CTX_data_scene(C);
  Object *ob;
  Mesh *mesh;
  MultiresModifierData *mmd;
  bool ok = true;
  int a;

  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    ob = base->object;

    if (ob->type != OB_MESH) {
      BKE_report(
          op->reports, RPT_ERROR, "Baking of multires data only works with an active mesh object");

      ok = false;
      break;
    }

    mesh = id_cast<Mesh *>(ob->data);
    mmd = get_multires_modifier(scene, ob, false);

    /* Multi-resolution should be and be last in the stack */
    if (ok && mmd) {
      ModifierData *md;

      ok = mmd->totlvl > 0;

      for (md = static_cast<ModifierData *>(mmd->modifier.next); md && ok; md = md->next) {
        if (BKE_modifier_is_enabled(scene, md, eModifierMode_Realtime)) {
          ok = false;
        }
      }
    }
    else {
      ok = false;
    }

    if (!ok) {
      BKE_report(op->reports, RPT_ERROR, "Multires data baking requires multi-resolution object");

      break;
    }

    if (mesh->uv_map_names().is_empty()) {
      BKE_report(op->reports, RPT_ERROR, "Mesh should be unwrapped before multires data baking");

      ok = false;
    }
    else if (check_active_images) {
      const bke::AttributeAccessor attributes = mesh->attributes();
      const VArraySpan material_indices = *attributes.lookup<int>("material_index",
                                                                  bke::AttrDomain::Face);
      a = mesh->faces_num;
      while (ok && a--) {
        Image *ima = bake_object_image_get(*ob,
                                           material_indices.is_empty() ? 0 : material_indices[a]);

        if (!ima) {
          BKE_report(
              op->reports, RPT_ERROR, "You should have active texture to use multires baker");

          ok = false;
        }
        else {
          for (ImageTile &tile : ima->tiles) {
            ImageUser iuser;
            BKE_imageuser_default(&iuser);
            iuser.tile = tile.tile_number;

            ImBuf *ibuf = BKE_image_acquire_ibuf(ima, &iuser, nullptr);

            if (!ibuf) {
              BKE_report(
                  op->reports, RPT_ERROR, "Baking should happen to image with image buffer");

              ok = false;
            }
            else {
              if (ibuf->x <= 0 || ibuf->y <= 0 ||
                  (ibuf->byte_data() == nullptr && ibuf->float_data() == nullptr)) {
                ok = false;
              }

              if (ibuf->float_data() && !ELEM(ibuf->channels, 0, 4)) {
                ok = false;
              }

              if (!ok) {
                BKE_report(op->reports, RPT_ERROR, "Baking to unsupported image type");
              }
            }

            BKE_image_release_ibuf(ima, ibuf, nullptr);
          }
        }
      }
    }

    if (!ok) {
      break;
    }
  }
  CTX_DATA_END;

  return ok;
}

/* Preflight every selected mesh before clearing images or allocating job
 * state. Partial publication of other objects is allowed; baking is not. */
static bool multiresbake_flush_selected(bContext *C, wmOperator *op)
{
  /* Reject incompatible open edit transactions on every selected owner
   * before publishing any one of them. The generic flush boundary is not
   * an editor-stroke lifetime lock. */
  bool busy = false;
  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    const Object *ob = base->object;
    const SculptSession *ss = ob && ob->runtime ? ob->runtime->sculpt_session : nullptr;
    busy |= ss && (ss->cache || ss->filter_cache || ss->expand_cache);
  }
  CTX_DATA_END;
  if (busy) {
    BKE_report(op->reports, RPT_ERROR, "Finish the active Sculpt operation before Multires baking");
    return false;
  }
  bool ok = true;
  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    if (!multires_flush_sculpt_updates(base->object)) {
      ok = false;
    }
  }
  CTX_DATA_END;
  if (!ok) {
    BKE_report(op->reports, RPT_ERROR,
               "Cannot bake Multires: sculpt publication failed; pending edits retained");
  }
  return ok;
}

/* The native leading-deform mesh contains Shape Keys and enabled deform-only
 * modifiers before the first constructive modifier. It is a borrowed graph
 * result: retain original topology/UV/MDisps, and snapshot only coordinates
 * into a detached cage when a deformation actually exists. */
static bool multiresbake_capture_cage(Depsgraph *depsgraph,
                                      Scene *scene,
                                      Object &object,
                                      Mesh *&r_mesh,
                                      OwnedBakeCage &r_owned,
                                      ReportList *reports)
{
  r_mesh = id_cast<Mesh *>(object.data);
  MultiresModifierData *mmd = get_multires_modifier(scene, &object, false);
  if (!depsgraph || !r_mesh || !mmd) {
    return false;
  }
  Object *object_eval = DEG_get_evaluated(depsgraph, &object);
  ModifierData *evaluated = BKE_modifier_get_evaluated(depsgraph, &object, &mmd->modifier);
  const Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
  if (!object_eval || !evaluated || !scene_eval) {
    return false;
  }
  bool needs_deform = r_mesh->key != nullptr ||
                      (object_eval->parent && object_eval->partype == PARSKEL);
  bool found = false;
  for (ModifierData &md : object_eval->modifiers) {
    if (&md == evaluated) {
      found = true;
      break;
    }
    if (!BKE_modifier_is_enabled(scene_eval, &md, eModifierMode_Realtime)) {
      continue;
    }
    if (BKE_modifier_get_info(md.type)->type != ModifierTypeType::OnlyDeform) {
      BKE_report(reports, RPT_ERROR, "Multires bake requires topology-preserving input modifiers");
      return false;
    }
    needs_deform = true;
  }
  if (!found) {
    return false;
  }
  if (!needs_deform) {
    return true;
  }
  if (object_eval == &object || object.mode != OB_MODE_OBJECT) {
    BKE_report(reports, RPT_ERROR, "Switch to Object Mode to bake evaluated Multires deformation");
    return false;
  }
  const Mesh *deformed = bke::mesh_get_eval_deform(
      depsgraph, scene_eval, object_eval, &CD_MASK_BAREMESH);
  if (!deformed || deformed->verts_num != r_mesh->verts_num ||
      deformed->edges_num != r_mesh->edges_num ||
      deformed->faces_num != r_mesh->faces_num ||
      deformed->corners_num != r_mesh->corners_num ||
      !std::equal(deformed->corner_verts().begin(), deformed->corner_verts().end(),
                  r_mesh->corner_verts().begin()) ||
      !std::equal(deformed->face_offsets().begin(), deformed->face_offsets().end(),
                  r_mesh->face_offsets().begin()))
  {
    BKE_report(reports, RPT_ERROR, "Evaluated Multires input topology differs from the original cage");
    return false;
  }
  const Span<float3> positions = deformed->vert_positions();
  for (const float3 &position : positions) {
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
      BKE_report(reports, RPT_ERROR, "Non-finite evaluated Multires input positions");
      return false;
    }
  }
  r_owned.reset(BKE_mesh_copy_for_eval(*r_mesh));
  if (!r_owned) {
    return false;
  }
  r_owned->vert_positions_for_write().copy_from(positions);
  r_owned->tag_positions_changed();
  r_mesh = r_owned.get();
  return true;
}

/* Only a synchronous caller may borrow the evaluated Shrinkwrap target.
 * The job path refuses live projection rather than querying a changing graph
 * or silently producing maps without the projection. */
static bool multiresbake_capture_shrinkwrap(Depsgraph *depsgraph,
                                           Object &object,
                                           MultiresModifierData &original,
                                           MultiresBakeRender *sync_bake,
                                           ReportList *reports)
{
  ModifierData *md_eval = BKE_modifier_get_evaluated(depsgraph, &object, &original.modifier);
  if (!md_eval || md_eval->type != eModifierType_Multires) {
    return false;
  }
  const auto &evaluated = *reinterpret_cast<const MultiresModifierData *>(md_eval);
  const bool original_active = original.sculpt_shrinkwrap_enabled &&
      original.sculpt_shrinkwrap_target && original.sculpt_shrinkwrap_strength > 0.0f;
  const bool evaluated_active = evaluated.sculpt_shrinkwrap_enabled &&
      evaluated.sculpt_shrinkwrap_target && evaluated.sculpt_shrinkwrap_strength > 0.0f;
  if (original_active != evaluated_active) {
    BKE_report(reports, RPT_ERROR, "Evaluated Shrinkwrap activation differs from Multires source");
    return false;
  }
  if (!evaluated_active) {
    return true;
  }
  if (!sync_bake) {
    BKE_report(reports, RPT_ERROR, "Live Multires Shrinkwrap currently requires synchronous Bake");
    return false;
  }
  Object *object_eval = DEG_get_evaluated(depsgraph, &object);
  if (!object_eval || object_eval == &object || object.mode != OB_MODE_OBJECT ||
      !std::isfinite(evaluated.sculpt_shrinkwrap_strength) ||
      !std::isfinite(evaluated.sculpt_shrinkwrap_offset) ||
      !std::isfinite(evaluated.sculpt_shrinkwrap_project_limit))
  {
    BKE_report(reports, RPT_ERROR, "Invalid evaluated Multires Shrinkwrap context");
    return false;
  }
  sync_bake->shrinkwrap_depsgraph = depsgraph;
  sync_bake->shrinkwrap_object = object_eval;
  sync_bake->shrinkwrap_modifier = &evaluated;
  return true;
}

/* Borrow original payloads only during synchronous preparation. The
 * descriptor list is private and is never passed to modifier free/copy,
 * registered in Main or retained by a raster worker. */
struct BakeLayerFrameView {
  MultiresModifierData modifier;
  Vector<MultiresSculptLayer> layers;

  BakeLayerFrameView(const BakeLayerFrameView &) = delete;
  BakeLayerFrameView &operator=(const BakeLayerFrameView &) = delete;
  BakeLayerFrameView(const MultiresModifierData &source,
                     const MultiresModifierData &evaluated)
  {
    modifier.modifier.persistent_uid = source.modifier.persistent_uid;
    modifier.lvl = source.lvl;
    modifier.sculptlvl = source.sculptlvl;
    modifier.renderlvl = source.renderlvl;
    modifier.totlvl = source.totlvl;
    modifier.flags = source.flags;
    modifier.quality = source.quality;
    modifier.uv_smooth = source.uv_smooth;
    modifier.boundary_smooth = source.boundary_smooth;
    modifier.sculpt_layer_uid_high_water = source.sculpt_layer_uid_high_water;
    modifier.sculpt_corner_ids = source.sculpt_corner_ids;
    modifier.sculpt_corner_ids_num = source.sculpt_corner_ids_num;
    /* Texture ID remains the verified original resource. Modifier controls
     * come from the evaluated frame; the mapping transform is captured
     * separately. Never let a graph-owned texture escape to a worker. */
    modifier.sculpt_displacement_texture = source.sculpt_displacement_texture;
    modifier.sculpt_displacement_enabled = evaluated.sculpt_displacement_enabled;
    modifier.sculpt_displacement_mapping = evaluated.sculpt_displacement_mapping;
    modifier.sculpt_displacement_strength = evaluated.sculpt_displacement_strength;
    modifier.sculpt_displacement_midlevel = evaluated.sculpt_displacement_midlevel;
    std::memcpy(modifier.sculpt_displacement_uv_layer, evaluated.sculpt_displacement_uv_layer,
                sizeof(modifier.sculpt_displacement_uv_layer));
    modifier.sculpt_shrinkwrap_enabled = source.sculpt_shrinkwrap_enabled;
    modifier.sculpt_shrinkwrap_target = source.sculpt_shrinkwrap_target;
    modifier.sculpt_shrinkwrap_strength = source.sculpt_shrinkwrap_strength;
    layers.reserve(source.sculpt_layers.count());
    auto eval_layer = evaluated.sculpt_layers.begin();
    for (const MultiresSculptLayer &layer : source.sculpt_layers) {
      layers.append(layer);
      MultiresSculptLayer &view = layers.last();
      view.next = view.prev = nullptr;
      view.strength = (*eval_layer).strength;
      view.flag = (layer.flag & ~MULTIRES_SCULPT_LAYER_VISIBLE) |
                  ((*eval_layer).flag & MULTIRES_SCULPT_LAYER_VISIBLE);
      ++eval_layer;
    }
    /* Link after all allocation; vector addresses never change afterwards. */
    for (MultiresSculptLayer &view : layers) {
      BLI_addtail(&modifier.sculpt_layers, &view);
    }
  }
};
using OwnedBakeLayerFrame = std::unique_ptr<BakeLayerFrameView>;

/* Payload authority stays with the original modifier after Sculpt flush.
 * A private scalar overlay is required only when the evaluated frame
 * differs. No evaluated layer payload is borrowed. */
static bool multiresbake_capture_source(Depsgraph *depsgraph,
                                        Scene *scene,
                                        Object &object,
                                        MultiresModifierData *&r_modifier,
                                        float4x4 &r_mapping,
                                        OwnedBakeLayerFrame &r_frame,
                                        ReportList *reports)
{
  r_modifier = get_multires_modifier(scene, &object, false);
  if (!depsgraph || !r_modifier) {
    BKE_report(reports, RPT_ERROR, "Cannot resolve Multires bake source");
    return false;
  }
  ModifierData *evaluated = BKE_modifier_get_evaluated(depsgraph, &object, &r_modifier->modifier);
  const Object *object_eval = DEG_get_evaluated(depsgraph, &object);
  if (!evaluated || evaluated->type != eModifierType_Multires || !object_eval) {
    BKE_report(reports, RPT_ERROR, "Cannot resolve evaluated Multires bake source");
    return false;
  }
  const auto &mmd_eval = *reinterpret_cast<const MultiresModifierData *>(evaluated);
  const auto &mmd = *r_modifier;
  if (mmd.sculpt_layers.count() != mmd_eval.sculpt_layers.count() ||
      mmd.lvl != mmd_eval.lvl || mmd.totlvl != mmd_eval.totlvl)
  {
    BKE_report(reports, RPT_ERROR, "Multires evaluation differs from the published bake source");
    return false;
  }
  bool frame_differs = false;
  auto eval_layer = mmd_eval.sculpt_layers.begin();
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    const MultiresSculptLayer &evaluated_layer = *eval_layer;
    if (layer.sculpt_uid != evaluated_layer.sculpt_uid ||
        !std::isfinite(layer.strength) || !std::isfinite(evaluated_layer.strength))
    {
      BKE_report(reports, RPT_ERROR, "Invalid evaluated Sculpt Layer identity or strength");
      return false;
    }
    frame_differs |= ((layer.flag ^ evaluated_layer.flag) & MULTIRES_SCULPT_LAYER_VISIBLE) ||
                     layer.strength != evaluated_layer.strength;
    ++eval_layer;
  }
  /* Identity, not CoE pointer equality: a distinct evaluated texture may
   * refer to the same original ID. Internal texture animation is a separate
   * snapshot problem; this overlay freezes only modifier-level controls. */
  const auto *evaluated_texture_source = mmd_eval.sculpt_displacement_texture ?
      DEG_get_original(mmd_eval.sculpt_displacement_texture) : nullptr;
  if (evaluated_texture_source != mmd.sculpt_displacement_texture) {
    BKE_report(reports, RPT_ERROR, "Evaluated Multires displacement texture identity changed");
    return false;
  }
  if (!std::isfinite(mmd_eval.sculpt_displacement_strength) ||
      !std::isfinite(mmd_eval.sculpt_displacement_midlevel) ||
      mmd_eval.sculpt_displacement_mapping < 0 || mmd_eval.sculpt_displacement_mapping > 3 ||
      !std::memchr(mmd_eval.sculpt_displacement_uv_layer, '\0',
                   sizeof(mmd_eval.sculpt_displacement_uv_layer)) ||
      !std::memchr(mmd.sculpt_displacement_uv_layer, '\0',
                   sizeof(mmd.sculpt_displacement_uv_layer)) ||
      !std::memchr(mmd_eval.sculpt_displacement_map_bone, '\0',
                   sizeof(mmd_eval.sculpt_displacement_map_bone)))
  {
    BKE_report(reports, RPT_ERROR, "Invalid evaluated Multires displacement controls");
    return false;
  }
  frame_differs |= mmd.sculpt_displacement_enabled != mmd_eval.sculpt_displacement_enabled ||
      mmd.sculpt_displacement_mapping != mmd_eval.sculpt_displacement_mapping ||
      mmd.sculpt_displacement_strength != mmd_eval.sculpt_displacement_strength ||
      mmd.sculpt_displacement_midlevel != mmd_eval.sculpt_displacement_midlevel ||
      std::strcmp(mmd.sculpt_displacement_uv_layer, mmd_eval.sculpt_displacement_uv_layer) != 0;
  if (frame_differs) {
    r_frame = std::make_unique<BakeLayerFrameView>(mmd, mmd_eval);
  }
  if (!RE_multires_bake_source_supported(mmd) ||
      !RE_multires_bake_source_supported(r_frame ? r_frame->modifier : mmd))
  {
    BKE_report(reports, RPT_ERROR,
               "Corrected Multires Axis/Low bake is not yet qualified for this mode or level");
    return false;
  }
  r_mapping = multires_texture_mapping_matrix(mmd_eval, *object_eval);
  for (int col = 0; col < 4; ++col) {
    for (int row = 0; row < 4; ++row) {
      if (!std::isfinite(r_mapping[col][row])) {
        BKE_report(reports, RPT_ERROR, "Invalid Multires displacement mapping transform");
        return false;
      }
    }
  }
  return true;
}

static wmOperatorStatus multiresbake_image_exec_locked(bContext *C, wmOperator *op)
{
  Scene *scene = CTX_data_scene(C);
  int objects_baked = 0;
  bool failed = false;

  if (!multiresbake_check(C, op) || !multiresbake_flush_selected(C, op)) {
    return OPERATOR_CANCELLED;
  }

  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  Vector<OwnedBakeCage> owned_cages;
  Vector<OwnedBakeLayerFrame> owned_frames;
  Vector<MultiresBakeRender> prepared;
  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    Object &object = *base->object;
    BLI_assert(object.type == OB_MESH);

    MultiresBakeRender bake;

    /* Copy data stored in job descriptor. */
    bake.bake_margin = scene->r.bake.margin;
    if (scene->r.bake.type == R_BAKE_NORMALS) {
      bake.bake_margin_type = R_BAKE_EXTEND;
    }
    else {
      bake.bake_margin_type = eBakeMarginType(scene->r.bake.margin_type);
    }
    bake.type = eBakeType(scene->r.bake.type);
    bake.displacement_space = eBakeSpace(scene->r.bake.displacement_space);
    bake.use_low_resolution_mesh = scene->r.bake.flag & R_BAKE_LORES_MESH;

    bake.ob_image = bake_object_image_get_array(object);

    OwnedBakeCage owned_cage;
    OwnedBakeLayerFrame owned_frame;
    if (!multiresbake_capture_cage(depsgraph, scene, object, bake.base_mesh,
                                  owned_cage, op->reports) ||
        !multiresbake_capture_source(depsgraph, scene, object, bake.multires_modifier,
                                     bake.texture_mapping_matrix, owned_frame, op->reports) ||
        !multiresbake_capture_shrinkwrap(depsgraph, object, *bake.multires_modifier,
                                        &bake, op->reports))
    {
      failed = true;
      break;
    }
    if (owned_frame) {
      bake.multires_modifier = &owned_frame->modifier;
    }
    owned_frames.append(std::move(owned_frame));
    owned_cages.append(std::move(owned_cage));
    prepared.append(std::move(bake));
  }
  CTX_DATA_END;

  if (failed) {
    return OPERATOR_CANCELLED;
  }
  Set<Image *> cleared_images;
  for (MultiresBakeRender &bake : prepared) {
    bake.cleared_images = (scene->r.bake.flag & R_BAKE_CLEAR) ? &cleared_images : nullptr;
    if (!RE_multires_bake_images(bake)) {
      failed = true;
      break;
    }
    objects_baked++;
  }

  if (failed) {
    BKE_report(op->reports, RPT_ERROR, "Cannot prepare Multires bake surface; images may be partially updated");
    return OPERATOR_CANCELLED;
  }
  if (!objects_baked) {
    BKE_report(op->reports, RPT_ERROR, "No objects found to bake from");
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

/**
 * Multi-resolution-bake adopted for job-system executing.
 */
static bool multiresbake_prepared_job_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_BAKE_PREPARED_JOB_V01");
  return value && value[0] == '1' && value[1] == '\0';
}

static bool init_multiresbake_job(bContext *C, MultiresBakeJob *bkj, ReportList *reports)
{
  Scene *scene = CTX_data_scene(C);
  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  bool ok = true;

  /* backup scene settings, so their changing in UI would take no effect on baker */
  bkj->scene = scene;
  bkj->bake_margin = scene->r.bake.margin;
  if (scene->r.bake.type == R_BAKE_NORMALS) {
    bkj->bake_margin_type = R_BAKE_EXTEND;
  }
  else {
    bkj->bake_margin_type = eBakeMarginType(scene->r.bake.margin_type);
  }
  bkj->type = eBakeType(scene->r.bake.type);
  bkj->displacement_space = eBakeSpace(scene->r.bake.displacement_space);
  bkj->use_low_resolution_mesh = scene->r.bake.flag & R_BAKE_LORES_MESH;
  bkj->bake_clear = scene->r.bake.flag & R_BAKE_CLEAR;

  const bool prepared_enabled = multiresbake_prepared_job_enabled();
  int selected_count = 0;
  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    if (base->object) {
      selected_count++;
    }
  }
  CTX_DATA_END;

  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    Object &object = *base->object;
    BLI_assert(object.type == OB_MESH);

    MultiresBakerJobData *data = MEM_new<MultiresBakerJobData>(__func__);

    data->ob_image = bake_object_image_get_array(object);
    OwnedBakeLayerFrame owned_frame;

    if (!multiresbake_capture_cage(depsgraph, scene, object, data->base_mesh,
                                  data->owned_cage, reports) ||
        !multiresbake_capture_source(depsgraph, scene, object, data->multires_modifier,
                                     data->texture_mapping_matrix, owned_frame, reports))
    {
      MEM_delete(data);
      ok = false;
      break;
    }

    MultiresBakeRender prepare;
    prepare.base_mesh = data->base_mesh;
    prepare.multires_modifier = data->multires_modifier;
    prepare.texture_mapping_matrix = data->texture_mapping_matrix;
    prepare.type = bkj->type;
    prepare.displacement_space = bkj->displacement_space;
    prepare.use_low_resolution_mesh = bkj->use_low_resolution_mesh;
    if (!multiresbake_capture_shrinkwrap(depsgraph, object, *data->multires_modifier,
                                        prepared_enabled ? &prepare : nullptr, reports))
    {
      MEM_delete(data);
      ok = false;
      break;
    }
    if (owned_frame && !prepared_enabled) {
      BKE_report(reports, RPT_ERROR, "Evaluated Multires animation requires synchronous Bake");
      MEM_delete(data);
      ok = false;
      break;
    }
    if (owned_frame) {
      prepare.multires_modifier = &owned_frame->modifier;
    }
    if (prepare.shrinkwrap_modifier || owned_frame) {
      /* Bound the retained HR surface count to one. Do not prepare all
       * selected objects on the main thread or copy a dense master. */
      if (selected_count != 1 || G.is_rendering ||
          WM_jobs_has_running(CTX_wm_manager(C)))
      {
        BKE_report(reports, RPT_ERROR,
                   "Experimental evaluated Multires Bake requires one selected object and no active jobs");
        MEM_delete(data);
        ok = false;
        break;
      }
      G.is_break = false;
      data->prepared.reset(RE_multires_bake_prepare(prepare));
      if (!data->prepared) {
        BKE_report(reports, RPT_ERROR, "Cannot prepare detached evaluated Multires surface");
        MEM_delete(data);
        ok = false;
        break;
      }
      /* The prepared geometry owns its reference and samples. No source
       * mesh, modifier or graph pointer may be passed to the raster job. */
      data->base_mesh = nullptr;
      data->multires_modifier = nullptr;
      data->owned_cage.reset();
      for (Image *image : data->ob_image) {
        if (image && !data->retained_images.contains(image)) {
          data->retained_images.add(image);
          id_us_plus_no_lib(&image->id);
        }
      }
    }

    BLI_addtail(&bkj->data, data);
  }
  CTX_DATA_END;
  return ok;
}

static void multiresbake_startjob(void *bkv, wmJobWorkerStatus *worker_status)
{
  MultiresBakeJob *bkj = static_cast<MultiresBakeJob *>(bkv);
  int baked_objects = 0, tot_obj;

  tot_obj = bkj->data.count();

  Set<Image *> cleared_images;

  for (MultiresBakerJobData &data : bkj->data) {
    if (worker_status->stop || G.is_break) {
      break;
    }
    MultiresBakeRender bake;
    bake.cleared_images = bkj->bake_clear ? &cleared_images : nullptr;

    /* copy data stored in job descriptor */
    bake.bake_margin = bkj->bake_margin;
    bake.bake_margin_type = eBakeMarginType(bkj->bake_margin_type);
    bake.type = bkj->type;
    bake.displacement_space = bkj->displacement_space;
    bake.use_low_resolution_mesh = bkj->use_low_resolution_mesh;
    bake.ob_image = data.ob_image;

    bake.base_mesh = data.base_mesh;
    bake.multires_modifier = data.multires_modifier;
    bake.texture_mapping_matrix = data.texture_mapping_matrix;

    /* needed for proper progress bar */
    bake.num_total_objects = tot_obj;
    bake.num_baked_objects = baked_objects;

    bake.stop = &worker_status->stop;
    bake.do_update = &worker_status->do_update;
    bake.progress = &worker_status->progress;

    const bool success = data.prepared ?
                             RE_multires_bake_prepared(bake, *data.prepared) :
                             RE_multires_bake_images(bake);

    data.images = bake.images;
    if (!success) {
      BKE_report(worker_status->reports, RPT_WARNING,
                 "Multires bake failed or was canceled; images may be partially updated");
      worker_status->stop = true;
      break;
    }

    baked_objects++;
  }
}

static void multiresbake_freejob(void *bkv)
{
  MultiresBakeJob *bkj = static_cast<MultiresBakeJob *>(bkv);
  MultiresBakerJobData *data, *next;

  data = static_cast<MultiresBakerJobData *>(bkj->data.first);
  while (data) {
    next = data->next;

    /* delete here, since this delete will be called from main thread */
    for (Image *image : data->images) {
      BKE_image_partial_update_mark_full_update(image);
    }

    for (Image *image : data->retained_images) {
      id_us_min(&image->id);
    }
    MEM_delete(data);
    data = next;
  }

  if (bkj->locked_wm) {
    G.is_rendering = false;
    WM_locked_interface_set(bkj->locked_wm, false);
  }
  MEM_delete(bkj);
}

static wmOperatorStatus multiresbake_image_exec(bContext *C, wmOperator *op)
{
  Scene *scene = CTX_data_scene(C);
  if (WM_jobs_test(CTX_wm_manager(C), scene, WM_JOB_TYPE_OBJECT_BAKE_TEXTURE)) {
    BKE_report(op->reports, RPT_ERROR, "A Multires bake is already running");
    return OPERATOR_CANCELLED;
  }

  if (!multiresbake_check(C, op) || !multiresbake_flush_selected(C, op)) {
    return OPERATOR_CANCELLED;
  }

  /* The job has default member initializers. Construct it through the
   * typed allocator, matching MEM_delete on every exit. */
  MultiresBakeJob *bkr = MEM_new<MultiresBakeJob>(__func__);
  if (!init_multiresbake_job(C, bkr, op->reports)) {
    multiresbake_freejob(bkr);
    return OPERATOR_CANCELLED;
  }

  if (!bkr->data.first) {
    BKE_report(op->reports, RPT_ERROR, "No objects found to bake from");
    MEM_delete(bkr);
    return OPERATOR_CANCELLED;
  }

  /* setup job */
  wmJob *wm_job = WM_jobs_get(CTX_wm_manager(C),
                              CTX_wm_window(C),
                              scene,
                              "Baking Multires...",
                              WM_JOB_EXCL_RENDER | WM_JOB_PRIORITY | WM_JOB_PROGRESS,
                              WM_JOB_TYPE_OBJECT_BAKE_TEXTURE);
  WM_jobs_customdata_set(wm_job, bkr, multiresbake_freejob);
  WM_jobs_timer(wm_job, 0.5, NC_IMAGE, 0); /* TODO: only draw bake image, can we enforce this. */
  WM_jobs_callbacks(wm_job, multiresbake_startjob, nullptr, nullptr, nullptr);

  G.is_break = false;
  if (static_cast<const MultiresBakerJobData *>(bkr->data.first)->prepared) {
    /* Mirror native render's conservative interface exclusion while the
     * worker uses retained image IDs. This is not a universal Python/ID
     * mutation lease; keep the new route experimental. */
    bkr->locked_wm = CTX_wm_manager(C);
    G.is_rendering = true;
    WM_locked_interface_set_with_flags(bkr->locked_wm, REGION_DRAW_LOCK_RENDER);
  }

  WM_jobs_start(CTX_wm_manager(C), wm_job);
  WM_cursor_wait(false);

  /* add modal handler for ESC */
  WM_event_add_modal_handler(C, op);

  return OPERATOR_RUNNING_MODAL;
}

/* ****************** render BAKING ********************** */

/** Catch escape key to cancel. */
static wmOperatorStatus objects_bake_render_modal(bContext *C,
                                                  wmOperator * /*op*/,
                                                  const wmEvent *event)
{
  /* no running blender, remove handler and pass through */
  if (0 == WM_jobs_test(CTX_wm_manager(C), CTX_data_scene(C), WM_JOB_TYPE_OBJECT_BAKE_TEXTURE)) {
    return OPERATOR_FINISHED | OPERATOR_PASS_THROUGH;
  }

  /* running render */
  switch (event->type) {
    case EVT_ESCKEY:
      return OPERATOR_RUNNING_MODAL;
    default: {
      break;
    }
  }
  return OPERATOR_PASS_THROUGH;
}

static bool is_multires_bake(Scene *scene)
{
  if (ELEM(scene->r.bake.type,
           R_BAKE_NORMALS,
           R_BAKE_DISPLACEMENT,
           R_BAKE_VECTOR_DISPLACEMENT,
           R_BAKE_AO))
  {
    return scene->r.bake.flag & R_BAKE_MULTIRES;
  }

  return false;
}

static wmOperatorStatus objects_bake_render_invoke(bContext *C,
                                                   wmOperator *op,
                                                   const wmEvent * /*event*/)
{
  Scene *scene = CTX_data_scene(C);
  wmOperatorStatus result = OPERATOR_CANCELLED;

  result = multiresbake_image_exec(C, op);

  WM_event_add_notifier(C, NC_SCENE | ND_RENDER_RESULT, scene);

  return result;
}

static wmOperatorStatus bake_image_exec(bContext *C, wmOperator *op)
{
  Scene *scene = CTX_data_scene(C);
  wmOperatorStatus result = OPERATOR_CANCELLED;

  if (!is_multires_bake(scene)) {
    BLI_assert(0);
    return result;
  }

  result = multiresbake_image_exec_locked(C, op);

  WM_event_add_notifier(C, NC_SCENE | ND_RENDER_RESULT, scene);

  return result;
}

/* Explicit destinations are top-level Image Texture nodes named by the
 * caller. The same node name can bind a different image in each material.
 * No active-node changes, image allocation or source writes here. */
static Image *multiresbake_named_image(Object &object, const int slot, const char *name)
{
  Material *material = BKE_object_material_get(&object, slot + 1);
  if (!material || !material->nodetree) {
    return nullptr;
  }
  for (bNode &node : material->nodetree->nodes) {
    if (STREQ(node.name, name)) {
      return node.type_legacy == SH_NODE_TEX_IMAGE ? id_cast<Image *>(node.id) : nullptr;
    }
  }
  return nullptr;
}

static bool multiresbake_batch_image_valid(Image &image)
{
  if (!image.tiles.first) {
    return false;
  }
  for (ImageTile &tile : image.tiles) {
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile = tile.tile_number;
    ImBuf *ibuf = BKE_image_acquire_ibuf(&image, &user, nullptr);
    const bool valid = ibuf && ibuf->x > 0 && ibuf->y > 0 &&
                       (ibuf->byte_data() || ibuf->float_data()) &&
                       (!ibuf->float_data() || ELEM(ibuf->channels, 0, 4));
    BKE_image_release_ibuf(&image, ibuf, nullptr);
    if (!valid) {
      return false;
    }
  }
  return true;
}

struct MultipassMapInput {
  const char *enabled_property;
  const char *resolution_property;
  const char *node_property;
  const char *lowres_property;
  const char *image_suffix;
  eBakeType type;
  eBakeSpace space;
};

static const MultipassMapInput multipass_map_inputs[] = {
    {"bake_normal", "normal_resolution", "normal_node", nullptr, "Normal",
     R_BAKE_NORMALS, R_BAKE_SPACE_OBJECT},
    {"bake_vector_tangent", "vector_tangent_resolution", "vector_tangent_node",
     "vector_tangent_lowres", "Vector Tangent", R_BAKE_VECTOR_DISPLACEMENT, R_BAKE_SPACE_TANGENT},
    {"bake_vector_object", "vector_object_resolution", "vector_object_node",
     "vector_object_lowres", "Vector Object", R_BAKE_VECTOR_DISPLACEMENT, R_BAKE_SPACE_OBJECT},
    {"bake_displacement", "displacement_resolution", "displacement_node",
     "displacement_lowres", "Displacement", R_BAKE_DISPLACEMENT, R_BAKE_SPACE_OBJECT},
};

static bool multipass_map_enabled(wmOperator *op, const MultipassMapInput &input)
{
  return RNA_boolean_get(op->ptr, "use_map_selection") ?
             RNA_boolean_get(op->ptr, input.enabled_property) :
             !RNA_string_get(op->ptr, input.node_property).empty();
}

static int multipass_map_resolution(wmOperator *op, const MultipassMapInput &input)
{
  const int resolution = RNA_int_get(op->ptr, input.resolution_property);
  return resolution == 0 ? RNA_int_get(op->ptr, "geometry_resolution") : resolution;
}

/* Conservative tile discovery: clip each UV triangle against tile bounds.
 * Boundary-only contact does not allocate a tile. */
static bool multipass_udim_tiles(const Mesh &mesh,
                                StringRef uv_name,
                                Set<int> &tiles,
                                const int material_slot = -1)
{
  const auto uv = mesh.attributes().lookup<float2>(uv_name,
                                                  bke::AttrDomain::Corner);
  if (!uv || (*uv).size() != mesh.corners_num) {
    return false;
  }
  for (int i = 0; i < mesh.corners_num; ++i) {
    const float2 p = (*uv)[i];
    if (!std::isfinite(p.x) || !std::isfinite(p.y) ||
        p.x < 0 || p.x > 10 || p.y < 0 || p.y > 100) {
      return false;
    }
  }
  const Span<int3> tris = mesh.corner_tris();
  const Span<int> tri_faces = mesh.corner_tri_faces();
  const VArraySpan<int> material_indices = *mesh.attributes().lookup_or_default<int>(
      "material_index", bke::AttrDomain::Face, 0);
  for (const int tri_index : tris.index_range()) {
    if (material_slot >= 0 && material_indices[tri_faces[tri_index]] != material_slot) {
      continue;
    }
    const int3 &tri = tris[tri_index];
    const float2 a = (*uv)[tri[0]], b = (*uv)[tri[1]], c = (*uv)[tri[2]];
    const int xmin = std::max(0, int(std::floor(std::min({a.x,b.x,c.x}))));
    const int xmax = std::min(9, int(std::ceil(std::max({a.x,b.x,c.x}))) - 1);
    const int ymin = std::max(0, int(std::floor(std::min({a.y,b.y,c.y}))));
    const int ymax = std::min(99, int(std::ceil(std::max({a.y,b.y,c.y}))) - 1);
    for (int y = ymin; y <= ymax; ++y) {
      for (int x = xmin; x <= xmax; ++x) {
        if (tiles.contains(1001 + x + 10 * y)) {
          continue;
        }
        struct Point { double x, y; };
        Point p[12] = {{a.x,a.y},{b.x,b.y},{c.x,c.y}};
        int n = 3;
        for (int edge = 0; edge < 4 && n; ++edge) {
          Point q[12];
          int m = 0;
          const auto distance = [&](Point v) {
            switch (edge) {
              case 0: return v.x-x;
              case 1: return x+1-v.x;
              case 2: return v.y-y;
              default: return y+1-v.y;
            }
          };
          for (int i = 0; i < n; ++i) {
            const Point u = p[i], v = p[(i+1)%n];
            const double du = distance(u), dv = distance(v);
            if (du >= 0) q[m++] = u;
            if ((du >= 0) != (dv >= 0)) {
              const double t = du/(du-dv);
              q[m++] = {u.x+t*(v.x-u.x),u.y+t*(v.y-u.y)};
            }
          }
          n = m;
          std::copy(q,q+n,p);
        }
        double area = 0;
        for (int i = 1; i+1 < n; ++i) {
          area += (p[i].x-p[0].x)*(p[i+1].y-p[0].y) -
                  (p[i].y-p[0].y)*(p[i+1].x-p[0].x);
        }
        if (area != 0) {
          tiles.add(1001+x+10*y);
        }
      }
    }
  }
  return !tiles.is_empty();
}

/* The UI and execution resolve the same UV name. A single UV layer is
 * unambiguous even if the active-layer metadata was not initialized. */
static std::string multipass_resolve_uv(const Mesh &mesh, std::string requested)
{
  if (!requested.empty()) {
    for (const auto &name : mesh.uv_map_names()) {
      if (requested == std::string(name)) return requested;
    }
    return {};
  }
  requested = std::string(mesh.active_uv_map_name());
  if (requested.empty()) {
    const auto names = mesh.uv_map_names();
    if (names.size() == 1) {
      requested = std::string(*names.begin());
    }
  }
  return requested;
}

static void multipass_uv_preview(ui::Layout &layout,
                                const Mesh &mesh,
                                const std::string &uv_name,
                                const bool limited,
                                const int first,
                                const int last)
{
  const auto uv = mesh.attributes().lookup<float2>(uv_name, bke::AttrDomain::Corner);
  if (uv_name.empty() || !uv || (*uv).size() != mesh.corners_num) {
    layout.label("No valid UV map selected", ICON_ERROR);
    return;
  }
  const std::string resolved = "UV: " + uv_name;
  layout.label(resolved.c_str(), ICON_INFO);
  /* Avoid a complete triangle scan on every popup redraw for huge base meshes.
   * Execution always computes exact coverage without this preview limit. */
  if (mesh.faces_num > 250000 || mesh.corners_num > 1000000) {
    layout.label("Large UV layout: tiles determined at Bake", ICON_INFO);
    return;
  }
  Set<int> tiles;
  if (!multipass_udim_tiles(mesh, uv_name, tiles)) {
    layout.label("No valid UDIM triangle coverage", ICON_ERROR);
    return;
  }
  std::string summary;
  int count = 0;
  for (int tile = 1001; tile <= 2000; ++tile) {
    if (!tiles.contains(tile) || (limited && (tile < first || tile > last))) {
      continue;
    }
    if (count < 12) {
      if (!summary.empty()) {
        summary += ", ";
      }
      summary += std::to_string(tile);
    }
    ++count;
  }
  if (count == 0) {
    layout.label("No occupied tiles in selected range", ICON_ERROR);
    return;
  }
  const std::string status = std::to_string(count) + " occupied tiles: " + summary +
                             (count > 12 ? ", ..." : "");
  layout.label(status.c_str(), ICON_INFO);
}

/* Generated images have no external owner until successful geometric publication.
 * Failed setup or geometry baking removes only the newly allocated datablocks. */
struct MultipassNewImages {
  Main *bmain;
  Vector<Image *> images;
  bool published = false;
  Vector<unsigned int> identities;

  void track(Image *image)
  {
    /* Reserve both arrays before changing either logical size. */
    try {
      images.reserve(images.size() + 1);
      identities.reserve(identities.size() + 1);
    }
    catch (...) {
      if (bmain && image && ID_REAL_USERS(&image->id) == 1) {
        BKE_id_free(bmain, image);
      }
      throw;
    }
    images.append(image);
    identities.append(image->id.session_uid);
  }

  bool owns_live(const int64_t index) const
  {
    if (!bmain || index >= identities.size() || identities[index] == 0) {
      return false;
    }
    for (const Image &image : bmain->images) {
      if (&image == images[index] && image.id.session_uid == identities[index]) {
        return true;
      }
    }
    return false;
  }

  ~MultipassNewImages()
  {
    if (!published) {
      for (const int64_t i : images.index_range()) {
        if (owns_live(i) && ID_REAL_USERS(&images[i]->id) == 1) {
          BKE_id_free(bmain, images[i]);
        }
      }
    }
  }

  bool can_publish() const
  {
    if (published || images.is_empty() || images.size() != identities.size()) return false;
    for (const int64_t i : images.index_range()) {
      if (!owns_live(i) || ID_REAL_USERS(&images[i]->id) != 1) return false;
    }
    return true;
  }

  bool publish()
  {
    if (!can_publish()) return false;
    for (Image *image : images) {
      id_us_min(&image->id); /* Drop the initial allocation user. */
      id_fake_user_set(&image->id);
    }
    published = true;
    return true;
  }
};

/* Experimental job owns exactly one prepared payload and newly allocated images.
 * No object, modifier, depsgraph or operator pointer crosses the worker boundary. */
struct MultipassPreparedJob {
  explicit MultipassPreparedJob(Main *bmain) : generated{bmain, {}, false} {}

  MultipassNewImages generated;
  OwnedPreparedBake prepared;
  Vector<MultiresBakeRender> passes;
  Set<Image *> cleared_images;
  wmWindowManager *locked_wm = nullptr;
  bool previous_break = false;
  bool success = false;
};

static void multipass_prepared_start(void *data, wmJobWorkerStatus *status)
{
  auto &job = *static_cast<MultipassPreparedJob *>(data);
  if (!status->stop && !G.is_break) {
    for (MultiresBakeRender &pass : job.passes) {
      pass.stop = &status->stop;
      pass.progress = &status->progress;
      pass.do_update = &status->do_update;
    }
    job.success = job.passes.size() == 1 ?
        RE_multires_bake_prepared(job.passes[0], *job.prepared) :
        RE_multires_bake_prepared_group(job.passes.as_mutable_span(), *job.prepared);
    for (MultiresBakeRender &pass : job.passes) {
      pass.stop = nullptr;
      pass.progress = nullptr;
      pass.do_update = nullptr;
    }
  }
  if (!job.success || status->stop || G.is_break) {
    status->stop = true;
    BKE_report(status->reports, RPT_WARNING,
               "Multipass job failed or canceled; generated images will be discarded");
  }
  else {
    status->progress = 1.0f;
    status->do_update = true;
  }
}

/* WM invokes completed only for a ready, non-canceled job on the main thread.
 * A late cancel before this callback must not publish the staging images. */
static void multipass_prepared_completed(void *data)
{
  auto &job = *static_cast<MultipassPreparedJob *>(data);
  if (!job.success || G.is_break || !job.generated.publish()) {
    job.success = false;
    return;
  }
  for (Image *image : job.generated.images) {
    BKE_image_partial_update_mark_full_update(image);
  }
  WM_main_add_notifier(NC_ID | NA_ADDED, nullptr);
  WM_main_add_notifier(NC_IMAGE, nullptr);
}

static void multipass_prepared_free(void *data)
{
  auto *job = static_cast<MultipassPreparedJob *>(data);
  wmWindowManager *wm = job->locked_wm;
  const bool previous_break = job->previous_break;
  /* Discard unpublished images while editor exclusion still holds. WM has
   * stopped the worker (or it has completed) before freeing custom data. */
  MEM_delete(job);
  if (wm) {
    G.is_break = previous_break;
    G.is_rendering = false;
    WM_locked_interface_set(wm, false);
  }
  WM_main_add_notifier(NC_IMAGE, nullptr);
}

static bool multipass_prepared_enqueue(bContext *C,
                                       wmOperator *op,
                                       Scene *scene,
                                       MultipassNewImages &generated,
                                       MutableSpan<MultiresBakeRender> sources)
{
  if (sources.is_empty() || sources.size() > 4 || !generated.can_publish()) {
    return false;
  }
  wmWindowManager *wm = CTX_wm_manager(C);
  if (!wm || !CTX_wm_window(C) || G.is_rendering || WM_jobs_has_running(wm) ||
      WM_jobs_test(wm, scene, WM_JOB_TYPE_OBJECT_BAKE_TEXTURE))
  {
    BKE_report(op->reports, RPT_ERROR, "Finish active jobs before starting cancellable bake");
    return false;
  }

  /* Source evaluation and detached preparation remain on the main thread.
   * Do not silently fall back to a blocking bake on ownership refusal. */
  const bool previous_break = G.is_break;
  G.is_break = false;
  OwnedPreparedBake prepared(sources.size() == 1 ?
      RE_multires_bake_prepare(sources[0]) : RE_multires_bake_prepare_group(sources));
  if (!prepared || G.is_break || !generated.can_publish()) {
    G.is_break = previous_break;
    BKE_report(op->reports, RPT_ERROR,
               "Cannot detach this bake source; disable Experimental Cancellable Job or use a supported bake level");
    return false;
  }

  auto *job = MEM_new<MultipassPreparedJob>(__func__, generated.bmain);
  job->prepared = std::move(prepared);
  /* Fresh descriptors contain no borrowed geometry or invocation-local
   * stop pointers. The job owns the shared payload and clear ledger. */
  job->passes.reserve(sources.size());
  for (int64_t i = 0; i < sources.size(); ++i) {
    MultiresBakeRender &source = sources[i];
    MultiresBakeRender pass;
    pass.type = source.type;
    pass.displacement_space = source.displacement_space;
    pass.use_low_resolution_mesh = source.use_low_resolution_mesh;
    pass.bake_margin = source.bake_margin;
    pass.bake_margin_type = source.bake_margin_type;
    pass.ob_image = std::move(source.ob_image);
    pass.num_total_objects = int(sources.size());
    pass.num_baked_objects = int(i);
    pass.cleared_images = source.cleared_images ? &job->cleared_images : nullptr;
    job->passes.append(std::move(pass));
  }
  std::swap(job->generated.images, generated.images);
  std::swap(job->generated.identities, generated.identities);

  wmJob *wm_job = WM_jobs_get(wm,
                              CTX_wm_window(C),
                              scene,
                              "Baking Multires Maps...",
                              WM_JOB_EXCL_RENDER | WM_JOB_PROGRESS,
                              WM_JOB_TYPE_OBJECT_BAKE_TEXTURE);
  WM_jobs_customdata_set(wm_job, job, multipass_prepared_free);
  WM_jobs_timer(wm_job, 0.2, NC_IMAGE, NC_SCENE | ND_RENDER_RESULT);
  WM_jobs_callbacks_ex(wm_job, multipass_prepared_start, nullptr, nullptr, nullptr,
                       multipass_prepared_completed, nullptr);
  job->locked_wm = wm;
  job->previous_break = previous_break;
  G.is_rendering = true;
  WM_locked_interface_set_with_flags(wm, REGION_DRAW_LOCK_RENDER);
  WM_jobs_start(wm, wm_job);
  return true;
}

/* Initial native batch UI is deliberately synchronous and single-object:
 * the same evaluated source snapshot is used for every pass. In particular
 * this does not widen the detached async job's ownership contract. */
/* Invocation-owned capture. Keep all borrowed depsgraph references on the
 * synchronous path until asynchronous lifetime qualification is complete. */
struct MultipassBakeCapture {
  OwnedBakeCage owned_cage;
  OwnedBakeLayerFrame owned_frame;
  MultiresBakeRender source;
  Set<Image *> cleared_images;

  bool prepare(bContext *C, wmOperator *op, Scene *scene, Object *object,
               const std::string &geometry_uv, bool explicit_geometry_uv,
               bool experimental_gui_fusion, Vector<MultiresBakeRender> &passes)
  {
  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  if (!multiresbake_capture_cage(depsgraph, scene, *object, source.base_mesh,
                                 owned_cage, op->reports) ||
      !multiresbake_capture_source(depsgraph, scene, *object, source.multires_modifier,
                                   source.texture_mapping_matrix, owned_frame, op->reports) ||
      !multiresbake_capture_shrinkwrap(depsgraph, *object, *source.multires_modifier,
                                      &source, op->reports))
  {
    return false;
  }
  if (owned_frame) {
    source.multires_modifier = &owned_frame->modifier;
  }
  /* Select UVs only on an invocation-owned cage, never on the original ID. */
  if (explicit_geometry_uv && source.base_mesh->active_uv_map_name() != geometry_uv) {
    if (!owned_cage) {
      owned_cage.reset(BKE_mesh_copy_for_eval(*source.base_mesh));
      if (!owned_cage) return false;
      source.base_mesh = owned_cage.get();
    }
    const auto selected_uv = source.base_mesh->attributes().lookup<float2>(
        geometry_uv, bke::AttrDomain::Corner);
    if (!selected_uv || (*selected_uv).size() != source.base_mesh->corners_num) {
      BKE_report(op->reports, RPT_ERROR, "Selected UV missing from evaluated cage");
      return false;
    }
    source.base_mesh->uv_maps_active_set(geometry_uv);
    if (source.base_mesh->active_uv_map_name() != geometry_uv) {
      BKE_report(op->reports, RPT_ERROR, "Cannot select UV on private bake cage");
      return false;
    }
  }
  for (MultiresBakeRender &pass : passes) {
    /* Only independent generated targets in this blocking editor operator.
     * The renderer additionally checks main thread, job pointers and shrinkwrap. */
    pass.synchronous_editor_fusion = experimental_gui_fusion;
    pass.base_mesh = source.base_mesh;
    pass.multires_modifier = source.multires_modifier;
    pass.texture_mapping_matrix = source.texture_mapping_matrix;
    pass.shrinkwrap_depsgraph = source.shrinkwrap_depsgraph;
    pass.shrinkwrap_object = source.shrinkwrap_object;
    pass.shrinkwrap_modifier = source.shrinkwrap_modifier;
    pass.cleared_images = (scene->r.bake.flag & R_BAKE_CLEAR) ? &cleared_images : nullptr;
  }

  return true;
  }
};

/* Legacy calls infer secondary selection from names unless explicitly overridden. */
static bool multipass_color_enabled(wmOperator *op,const int index)
{
  if (index==1) return RNA_boolean_get(op->ptr,"polypaint");
  const std::string suffix="_"+std::to_string(index);
  const std::string enabled="polypaint_enabled"+suffix;
  if (RNA_struct_property_is_set(op->ptr,enabled.c_str())) {
    return RNA_boolean_get(op->ptr,enabled.c_str());
  }
  return !RNA_string_get(op->ptr,("polypaint_attribute"+suffix).c_str()).empty();
}

static wmOperatorStatus multiresbake_multipass_exec(bContext *C, wmOperator *op)
{
  const bool color_requested = RNA_boolean_get(op->ptr, "polypaint");
  const bool color_udim = RNA_boolean_get(op->ptr, "polypaint_auto_udim");
    struct ColorRequest {
      std::string attribute;
      int resolution, samples, margin, tile;
      std::string uv;
      bool consumed = false;
    };
  ColorRequest requests[4];
  int count = 0;
  enum class MixedPhase { Planning, Geometry, Color, Publication, Finished };
  MixedPhase phase = MixedPhase::Planning;
  std::atomic<bool> mixed_stop{false};
  const auto mixed_cancelled = [&]() {
    if (G.is_break) mixed_stop.store(true, std::memory_order_relaxed);
    return mixed_stop.load(std::memory_order_relaxed);
  };
  int completed_color_maps = 0;
  uint64_t completed_color_tiles = 0;
  double planned_color_work = 0.0;
  double completed_color_work = 0.0;
  /* Staging journal: only the producer's explicit handoff can enter this
   * transaction. Reserve all slots before raster work; no discovery by
   * comparing Main before and after the child bake. */
  struct ColorTransaction {
    Main *bmain;
    sculpt_paint::PolypaintBakeOutputs groups[4] = {};
    int group_count = 0;
    bool committed = false;

    Image *live_image(const int g, const int i) const
    {
      const auto &owned = groups[g];
      if (!bmain || !owned.images[i] || !owned.session_uids[i]) {
        return nullptr;
      }
      for (Image &image : bmain->images) {
        if (&image == owned.images[i] && image.id.session_uid == owned.session_uids[i]) {
          return &image;
        }
      }
      return nullptr;
    }

    bool valid_group(const int g, const int expected) const
    {
      if (expected < 1 || expected > 4 || groups[g].count != expected) {
        return false;
      }
      for (int i = 0; i < 4; ++i) {
        if (i >= expected) {
          if (groups[g].images[i] || groups[g].session_uids[i]) {
            return false;
          }
          continue;
        }
        Image *image = live_image(g, i);
        if (!image || ID_REAL_USERS(&image->id) != 1) {
          return false;
        }
        for (int prior = 0; prior <= g; ++prior) {
          const int limit = prior == g ? i : 4;
          for (int j = 0; j < limit; ++j) {
            if (groups[prior].images[j] == image) {
              return false;
            }
          }
        }
      }
      return true;
    }

    bool can_publish(const int expected) const
    {
      if (committed || !bmain || expected < 0 || expected > 4 ||
          group_count < 0 || group_count > 4) {
        return false;
      }
      int total = 0;
      for (int g = 0; g < group_count; ++g) {
        if (!valid_group(g, groups[g].count)) {
          return false;
        }
        total += groups[g].count;
      }
      return total == expected;
    }

    ~ColorTransaction()
    {
      if (!committed) {
        /* Inspect every recorded slot, including a rejected handoff. Do not
         * dereference a stale address or free an externally acquired ID. */
        for (int g = 0; g < group_count; ++g) {
          for (int i = 0; i < 4; ++i) {
            Image *image = live_image(g, i);
            if (image && ID_REAL_USERS(&image->id) == 1) {
              BKE_id_free(bmain, image);
            }
          }
        }
      }
    }

    /* Main thread only, immediately after successful ownership preflight.
     * No additional allocation, callback or fallible operation between
     * geometry and color adoption. */
    void adopt()
    {
      for (int g = 0; g < group_count; ++g) {
        for (int i = 0; i < groups[g].count; ++i) {
          Image *image = groups[g].images[i];
          id_us_min(&image->id);
          id_fake_user_set(&image->id);
        }
      }
      committed = true;
    }

    void notify(bContext *C) const
    {
      for (int g = 0; g < group_count; ++g) {
        for (int i = 0; i < groups[g].count; ++i) {
          WM_event_add_notifier(C, NC_IMAGE | NA_ADDED, groups[g].images[i]);
        }
      }
    }
  } transaction{CTX_data_main(C)};
  const auto bake_color = [&]() -> bool {
    phase = MixedPhase::Color;
    wmOperatorType *type = WM_operatortype_find("SCULPT_OT_multires_polypaint_uv_bake_v01", true);
    if (!type) return false;
    for (int i=0;i<count;++i) {
      if (mixed_cancelled()) return false;
      if (requests[i].consumed) continue;
      PointerRNA props = WM_operator_properties_create_ptr(type);
      struct PropertyGuard {
        PointerRNA &props;
        ~PropertyGuard()
        {
          WM_operator_properties_free(&props);
        }
      } property_guard{props};
      int group_count=0;
      for (int j=i;j<count;++j) {
        if (requests[j].consumed ||
            requests[j].resolution != requests[i].resolution ||
            requests[j].samples != requests[i].samples ||
            requests[j].margin != requests[i].margin ||
            (!color_udim && requests[j].tile != requests[i].tile) || requests[j].uv != requests[i].uv) continue;
        const std::string property = group_count ? "attribute_"+std::to_string(group_count+1) : "attribute";
        RNA_string_set(&props,property.c_str(),requests[j].attribute.c_str());
        requests[j].consumed=true;
        ++group_count;
      }
      RNA_string_set(&props,"uv_map",requests[i].uv.c_str());
      RNA_int_set(&props,"tile",requests[i].tile);
      RNA_boolean_set(&props,"auto_udim",color_udim);
      RNA_int_set(&props,"resolution",requests[i].resolution);
      RNA_int_set(&props,"samples",requests[i].samples);
      RNA_int_set(&props,"margin",requests[i].margin);
      uint64_t group_tiles = 0;
      if (!transaction.bmain || transaction.group_count >= 4) {
        return false;
      }
      const int g = transaction.group_count++;
      auto &outputs = transaction.groups[g];
      wmOperator child{};
      child.ptr = &props;
      child.reports = op->reports;
      child.type = type;
      const bool ok = sculpt_paint::polypaint_bake_unpublished(C, &child, outputs, &mixed_stop);
      const bool valid = ok && transaction.valid_group(g, group_count);
      if (valid) {
        for (int j = 0; j < outputs.count; ++j) {
          const Image &image = *outputs.images[j];
          if (image.source == IMA_SRC_TILED) {
            for (const ImageTile &tile : image.tiles) {
              (void)tile;
              ++group_tiles;
            }
          }
          else {
            ++group_tiles;
          }
        }
      }
      if (mixed_cancelled() || !valid) {
        BKE_reportf(op->reports, RPT_ERROR, "Multipass phase %d failed after %d of %d color maps (%llu output tiles)", int(phase), completed_color_maps, count, static_cast<unsigned long long>(completed_color_tiles));
        return false;
      }
      completed_color_maps += group_count;
      completed_color_tiles += group_tiles;
      completed_color_work += double(group_tiles) * requests[i].resolution *
                              requests[i].resolution * std::max(1, requests[i].samples);
    }
    if (mixed_cancelled()) return false;
    BKE_reportf(op->reports, RPT_INFO,
                "Polypaint: %d maps, %llu output tiles; estimated work %.0f / %.0f",
                completed_color_maps, static_cast<unsigned long long>(completed_color_tiles),
                completed_color_work, planned_color_work);
    return true;
  };
  Scene *scene = CTX_data_scene(C);
  const wmWindowManager *wm = CTX_wm_manager(C);
  if (!scene || !(scene->r.bake.flag & R_BAKE_MULTIRES) || G.is_rendering ||
      (wm && WM_jobs_has_running(wm)))
  {
    BKE_report(op->reports, RPT_ERROR, "Enable Bake from Multires and finish active jobs first");
    return OPERATOR_CANCELLED;
  }

  Object *object = nullptr;
  int selected_count = 0;
  CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
    object = base->object;
    selected_count++;
  }
  CTX_DATA_END;
  if (selected_count != 1 || object != CTX_data_active_object(C) ||
      object->type != OB_MESH || object->mode != OB_MODE_OBJECT)
  {
    BKE_report(op->reports, RPT_ERROR, "Select one active Multires mesh in Object Mode");
    return OPERATOR_CANCELLED;
  }
  const bool new_targets = RNA_boolean_get(op->ptr, "use_map_selection") &&
                           RNA_boolean_get(op->ptr, "create_new_images");
  int geometry_count = 0;
  for (const MultipassMapInput &input : multipass_map_inputs) {
    geometry_count += multipass_map_enabled(op, input) ? 1 : 0;
  }
  const bool geometry_requested = geometry_count != 0;
  if (geometry_requested && !new_targets && RNA_boolean_get(op->ptr, "protect_existing_images")) {
    BKE_report(op->reports, RPT_ERROR, "Protected baking requires Create New Images; existing destinations are not transactional");
    return OPERATOR_CANCELLED;
  }
  const bool cancellable = RNA_boolean_get(op->ptr, "experimental_cancellable_job");
  if (cancellable &&
      (G.background || !wm || !CTX_wm_window(C) || !new_targets || geometry_count < 1 ||
       color_requested || RNA_boolean_get(op->ptr, "insert_image_nodes")))
  {
    BKE_report(op->reports, RPT_ERROR,
               "Experimental Cancellable Job requires new geometry maps, no Polypaint or image nodes, and a window");
    return OPERATOR_CANCELLED;
  }
  if (!geometry_requested && !color_requested) {
    BKE_report(op->reports, RPT_ERROR, "Select at least one map");
    return OPERATOR_CANCELLED;
  }
  if (color_requested) {
    if (!WM_operatortype_find("SCULPT_OT_multires_polypaint_uv_bake_v01", true)) {
      BKE_report(op->reports, RPT_ERROR, "Polypaint bake operator unavailable");
      return OPERATOR_CANCELLED;
    }
    const Mesh &color_mesh = *id_cast<Mesh *>(object->data);
    std::string default_uv = RNA_string_get(op->ptr,"polypaint_uv_map");
    if (default_uv.empty()) default_uv=RNA_string_get(op->ptr,"geometry_uv_map");
    for (int i=1;i<=4;++i) {
      const std::string suffix=i==1 ? "" : "_"+std::to_string(i);
      if (!multipass_color_enabled(op,i)) continue;
      if (i>1 && RNA_string_get(op->ptr,("polypaint_attribute"+suffix).c_str()).empty()) {
        BKE_report(op->reports,RPT_ERROR,"Select an attribute for each enabled color output");
        return OPERATOR_CANCELLED;
      }
      std::string uv_name=i==1 ? default_uv : RNA_string_get(op->ptr,("polypaint_uv_map"+suffix).c_str());
      if (uv_name.empty()) uv_name=default_uv;
      uv_name = multipass_resolve_uv(color_mesh, std::move(uv_name));
      const auto uv=color_mesh.attributes().lookup<float2>(uv_name,bke::AttrDomain::Corner);
      if (uv_name.empty() || !uv || (*uv).size()!=color_mesh.corners_num) {
        BKE_report(op->reports,RPT_ERROR,"Invalid Polypaint UV map");
        return OPERATOR_CANCELLED;
      }
      for (int corner=0;corner<color_mesh.corners_num;++corner) {
        const float2 value=(*uv)[corner];
        if (!std::isfinite(value.x) || !std::isfinite(value.y) ||
            (color_udim && (value.x < 0 || value.x > 10 || value.y < 0 || value.y > 100))) {
          BKE_report(op->reports,RPT_ERROR,"Invalid Polypaint UV coordinate for selected tile mode");
          return OPERATOR_CANCELLED;
        }
      }
    }
    const MultiresModifierData *color_mmd=nullptr;
    for (const ModifierData &md : object->modifiers) {
      if (md.type != eModifierType_Multires) continue;
      if (color_mmd) {
        BKE_report(op->reports,RPT_ERROR,"Polypaint requires exactly one Multires modifier");
        return OPERATOR_CANCELLED;
      }
      color_mmd=reinterpret_cast<const MultiresModifierData *>(&md);
    }
    if (!color_mmd) {
      BKE_report(op->reports,RPT_ERROR,"Missing Polypaint Multires modifier");
      return OPERATOR_CANCELLED;
    }
    Set<std::string> names;
    for (int i=1;i<=4;++i) {
      if (!multipass_color_enabled(op,i)) continue;
      const std::string property=i==1 ? "polypaint_attribute" : "polypaint_attribute_"+std::to_string(i);
      std::string name = RNA_string_get(op->ptr, property.c_str());
      if (name.empty() && i==1) {
        name=color_mmd->sculpt_color_attribute;
        if (name.empty()) {
          BKE_report(op->reports,RPT_ERROR,"No active Polypaint attribute");
          return OPERATOR_CANCELLED;
        }
      }
      if (!name.empty() && !names.add(name)) {
        BKE_report(op->reports, RPT_ERROR, "Duplicate Polypaint attribute");
        return OPERATOR_CANCELLED;
      }
    }
  }
  /* Freeze the color plan before geometry allocation or raster writes. */
  if (color_requested) {
    for (int i=0;i<4;++i) {
      const std::string suffix = i ? "_" + std::to_string(i+1) : "";
      const std::string attribute = RNA_string_get(op->ptr, ("polypaint_attribute"+suffix).c_str());
      if (!multipass_color_enabled(op,i+1)) continue;
      if (i && attribute.empty()) return OPERATOR_CANCELLED;
      const auto setting = [&](const char *name) {
        const std::string base = std::string("polypaint_")+name;
        const int override_value = i ? RNA_int_get(op->ptr,(base+suffix).c_str()) : -1;
        return override_value < 0 ? RNA_int_get(op->ptr,base.c_str()) : override_value;
      };
      std::string uv = i ? RNA_string_get(op->ptr,("polypaint_uv_map"+suffix).c_str()) : "";
      if (uv.empty()) uv=RNA_string_get(op->ptr,"polypaint_uv_map");
      const Object *active = CTX_data_active_object(C);
      if (!active || active->type != OB_MESH) return OPERATOR_CANCELLED;
      if (uv.empty()) uv=RNA_string_get(op->ptr,"geometry_uv_map");
      uv = multipass_resolve_uv(*id_cast<Mesh *>(active->data), std::move(uv));
      if (uv.empty()) return OPERATOR_CANCELLED;
      const int resolution = setting("resolution");
      const int samples = setting("samples");
      const int margin = setting("margin");
      const int tile = setting("tile");
      if (resolution < 64 || resolution > 16384 || samples < 1 || samples > 4 ||
          margin < 0 || margin > 64 || tile < 1001 || tile > 2000) {
        BKE_report(op->reports, RPT_ERROR, "Invalid Polypaint output settings");
        return OPERATOR_CANCELLED;
      }
      requests[count++] = {attribute,resolution,samples,margin,tile,uv,false};
    }
  }
  const Mesh &geometry_mesh = *id_cast<Mesh *>(object->data);
  const std::string geometry_uv = multipass_resolve_uv(
      geometry_mesh, RNA_string_get(op->ptr, "geometry_uv_map"));
  const bool explicit_geometry_uv = !geometry_uv.empty();
  if (geometry_requested) {
    const auto uv = geometry_mesh.attributes().lookup<float2>(geometry_uv, bke::AttrDomain::Corner);
    if (geometry_uv.empty() || !uv || (*uv).size() != geometry_mesh.corners_num) {
      BKE_report(op->reports, RPT_ERROR, "Missing or invalid geometry UV map");
      return OPERATOR_CANCELLED;
    }
    for (const int corner : IndexRange(geometry_mesh.corners_num)) {
      const float2 value=(*uv)[corner];
      if (!std::isfinite(value.x) || !std::isfinite(value.y)) {
        BKE_report(op->reports,RPT_ERROR,"Geometry UV contains non-finite coordinates");
        return OPERATOR_CANCELLED;
      }
    }
  }
  Set<int> occupied_tiles;
  const bool auto_udim = new_targets && RNA_boolean_get(op->ptr, "auto_udim");
  if (geometry_requested && auto_udim &&
      !multipass_udim_tiles(geometry_mesh, geometry_uv, occupied_tiles)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid or empty UDIM UV coverage");
    return OPERATOR_CANCELLED;
  }
  if (geometry_requested && auto_udim && RNA_boolean_get(op->ptr, "limit_udim_tiles")) {
    const int first = RNA_int_get(op->ptr, "udim_first");
    const int last = RNA_int_get(op->ptr, "udim_last");
    Set<int> selected;
    for (const int number : occupied_tiles) {
      if (number >= first && number <= last) {
        selected.add(number);
      }
    }
    if (first > last || selected.is_empty()) {
      BKE_report(op->reports, RPT_ERROR, "Selected UDIM range contains no occupied tiles");
      return OPERATOR_CANCELLED;
    }
    occupied_tiles = std::move(selected);
  }
  if (color_requested || (geometry_requested && new_targets)) {
    uint64_t geometry_estimate = 0;
    uint64_t color_permanent = 0;
    uint64_t color_scratch = 0;
    if (color_requested) {
      /* Admission and execution consume the same frozen requests. */
      for (int i=0;i<count;++i) {
        const int size=requests[i].resolution;
        if (size<64 || size>16384) {
          BKE_report(op->reports,RPT_ERROR,"Color resolution must be 64-16384 pixels or inherit (-1)");
          return OPERATOR_CANCELLED;
        }
        uint64_t tile_count=1;
        if (color_udim) {
          const std::string &uv_name=requests[i].uv;
          const auto uv=geometry_mesh.attributes().lookup<float2>(uv_name,bke::AttrDomain::Corner);
          if (!uv || (*uv).size()!=geometry_mesh.corners_num) return OPERATOR_CANCELLED;
          /* Bound patch coverage by each face's UV bounding box. Unlike triangle
           * coverage this also admits bilinear Polypaint patches on concave faces. */
          Set<int> candidates;
          const auto faces = geometry_mesh.faces();
          for (const int face_index : faces.index_range()) {
            const IndexRange face = faces[face_index];
            if (face.size()<3) continue;
            float2 lo=(*uv)[face.start()],hi=lo;
            for (const int ci : face) {
              const float2 p=(*uv)[ci];
              lo.x=std::min(lo.x,p.x); lo.y=std::min(lo.y,p.y);
              hi.x=std::max(hi.x,p.x); hi.y=std::max(hi.y,p.y);
            }
            const int xmin=std::max(0,int(std::floor(lo.x-0.0001f)));
            const int xmax=std::min(9,int(std::floor(hi.x+0.0001f)));
            const int ymin=std::max(0,int(std::floor(lo.y-0.0001f)));
            const int ymax=std::min(99,int(std::floor(hi.y+0.0001f)));
            for (int y=ymin;y<=ymax;++y) for (int x=xmin;x<=xmax;++x)
              candidates.add(1001+x+10*y);
          }
          tile_count=std::max<uint64_t>(1,candidates.size());
        }
        const uint64_t pixels=uint64_t(size)*size;
        /* Upper-bound tile estimate, not a measured runtime prediction. */
        planned_color_work += double(pixels) * tile_count * std::max(1, requests[i].samples);
        color_permanent += (pixels*20+(64ull<<10))*tile_count;
        /* Sum per-output scratch: compatible color outputs may run together. */
        color_scratch += pixels*64+(64ull<<20);
      }
    }
    if (new_targets) {
      for (const MultipassMapInput &input : multipass_map_inputs) {
        if (!multipass_map_enabled(op, input)) {
          continue;
        }
        const int resolution = multipass_map_resolution(op, input);
        if (resolution < 64 || resolution > 16384) {
          BKE_report(op->reports, RPT_ERROR, "Map resolution must be 64-16384 pixels or inherit (0)");
          return OPERATOR_CANCELLED;
        }
        /* Float RGBA targets plus preliminary allowance for raster scratch.
         * This is not a bound for evaluated geometry or subdivision memory. */
        geometry_estimate += uint64_t(resolution) * uint64_t(resolution) * 64 *
                    (auto_udim ? occupied_tiles.size() : 1);
      }
    }
    /* Keep the conservative cumulative admission until geometry lifetime
     * and grouped scratch peaks are measured. Report components separately. */
    const uint64_t estimate = (64ull << 20) + geometry_estimate +
                              color_permanent + color_scratch;
    uint64_t budget = 2ull << 30;
#ifdef _WIN32
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (!GlobalMemoryStatusEx(&memory)) {
      BKE_report(op->reports, RPT_ERROR, "Cannot verify available memory for mixed bake");
      return OPERATOR_CANCELLED;
    }
    const uint64_t available = uint64_t(memory.ullAvailPhys);
    budget = available > (2ull << 30) ? (available - (2ull << 30)) / 2 : 0;
#endif
    if (estimate > budget) {
      BKE_reportf(op->reports, RPT_ERROR,
                  "Estimated bake memory %llu MiB exceeds budget %llu MiB (geometry %llu, color images %llu, color scratch %llu MiB)",
                  static_cast<unsigned long long>((estimate + (1ull << 20) - 1) >> 20),
                  static_cast<unsigned long long>(budget >> 20),
                  static_cast<unsigned long long>(geometry_estimate >> 20),
                  static_cast<unsigned long long>(color_permanent >> 20),
                  static_cast<unsigned long long>(color_scratch >> 20));
      return OPERATOR_CANCELLED;
    }
  }
  if (color_requested && !geometry_requested) {
    if (!bake_color() || mixed_cancelled()) return OPERATOR_CANCELLED;
    phase = MixedPhase::Publication;
    if (!transaction.can_publish(count)) {
      BKE_report(op->reports, RPT_ERROR, "Color image ownership changed before publication");
      return OPERATOR_CANCELLED;
    }
    transaction.adopt();
    transaction.notify(C);
    phase = MixedPhase::Finished;
    return OPERATOR_FINISHED;
  }
  if (!multiresbake_check(C, op, false)) {
    return OPERATOR_CANCELLED;
  }

  Mesh *mesh = id_cast<Mesh *>(object->data);
  if (!mesh || mesh->faces_num == 0 || (!new_targets && object->totcol <= 0)) {
    BKE_report(op->reports, RPT_ERROR, "Multipass requires faces with material image destinations");
    return OPERATOR_CANCELLED;
  }
  const bke::AttributeAccessor attributes = mesh->attributes();
  const int slot_count = new_targets ? std::max(1, int(object->totcol)) : object->totcol;
  if (new_targets && !auto_udim) {
    /* Automatic targets currently cover tile 1001 only. Reject UDIM UVs
     * rather than silently dropping faces outside the generated atlas. */
    const auto uv = attributes.lookup<float2>(geometry_uv, bke::AttrDomain::Corner);
    if (!uv || (*uv).size() != mesh->corners_num) {
      BKE_report(op->reports, RPT_ERROR, "Missing active geometry UV map");
      return OPERATOR_CANCELLED;
    }
    for (int corner = 0; corner < mesh->corners_num; ++corner) {
      const float2 value = (*uv)[corner];
      if (!std::isfinite(value.x) || !std::isfinite(value.y) || value.x < 0.0f ||
          value.y < 0.0f || value.x > 1.0f || value.y > 1.0f)
      {
        BKE_report(op->reports, RPT_ERROR,
                   "Automatic images currently require UVs in tile 1001; use existing UDIM images");
        return OPERATOR_CANCELLED;
      }
    }
  }
  const VArraySpan<int> material_indices = *attributes.lookup_or_default<int>(
      "material_index", bke::AttrDomain::Face, 0);
  Set<int> used_slots;
  for (const int slot : material_indices) {
    if (slot < 0 || slot >= slot_count) {
      BKE_report(op->reports, RPT_ERROR, "Invalid face material slot");
      return OPERATOR_CANCELLED;
    }
    used_slots.add(slot);
  }

  /* The explicit map-selection path promises complete UV coverage. Check each
   * material against its own occupied tiles, not the union of other slots.
   * Legacy named-node scripts retain their prior partial-atlas behavior. */
  const bool validate_existing_tiles = !new_targets && RNA_boolean_get(op->ptr, "use_map_selection");
  Vector<Set<int>> slot_tiles(slot_count);
  if (validate_existing_tiles) {
    for (const int slot : used_slots) {
      if (!multipass_udim_tiles(*mesh, geometry_uv, slot_tiles[slot], slot)) {
        BKE_reportf(op->reports, RPT_ERROR, "Invalid UV coverage in material slot %d", slot + 1);
        return OPERATOR_CANCELLED;
      }
    }
  }

  const bool insert_nodes = new_targets && RNA_boolean_get(op->ptr, "insert_image_nodes");
  Set<bNodeTree *> target_trees;
  if (insert_nodes) {
    for (int slot : used_slots) {
      Material *material = BKE_object_material_get(object, slot + 1);
      if (!material || !material->nodetree || !ID_IS_EDITABLE(&material->id) ||
          !ID_IS_EDITABLE(&material->nodetree->id)) {
        BKE_report(op->reports, RPT_ERROR,
                   "Node insertion requires editable node materials in every used slot");
        return OPERATOR_CANCELLED;
      }
      target_trees.add(material->nodetree);
    }
  }
  MultipassNewImages generated{CTX_data_main(C), {}, false};
  Vector<MultiresBakeRender> passes;
  Set<Image *> all_images;
  /* Admit all destinations, including every UDIM tile, before any raster
   * output or pending sculpt publication. Duplicate images across maps
   * are rejected, but sharing one atlas within the same map is allowed. */
  for (const MultipassMapInput &input : multipass_map_inputs) {
    if (!multipass_map_enabled(op, input)) {
      continue;
    }
    const std::string node_name = RNA_string_get(op->ptr, input.node_property);
    if (!new_targets && node_name.empty()) {
      BKE_reportf(op->reports, RPT_ERROR, "Select an existing image node for %s", input.image_suffix);
      return OPERATOR_CANCELLED;
    }
    Image *new_image = nullptr;
    if (new_targets) {
      const int resolution = multipass_map_resolution(op, input);
      const std::string image_name = std::string(object->id.name + 2) + " - " + input.image_suffix;
      const float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
      new_image = BKE_image_add_generated(generated.bmain, resolution, resolution,
                                          image_name.c_str(), 32, true, IMA_GENTYPE_BLANK,
                                          color, false, true, auto_udim);
      if (new_image) {
        generated.track(new_image);
        if (auto_udim) {
          ImageTile *first = static_cast<ImageTile *>(new_image->tiles.first);
          if (!occupied_tiles.contains(1001)) {
            int lowest = 2000;
            for (int number : occupied_tiles) lowest = std::min(lowest, number);
            BKE_image_reassign_tile(new_image, first, lowest);
          }
          for (int number : occupied_tiles) {
            if (number == first->tile_number) continue;
            ImageTile *tile = BKE_image_add_tile(new_image, number, nullptr);
            if (!tile) return OPERATOR_CANCELLED;
            tile->gen_x = first->gen_x;
            tile->gen_y = first->gen_y;
            tile->gen_type = first->gen_type;
            tile->gen_flag = first->gen_flag;
            tile->gen_depth = first->gen_depth;
            std::copy_n(first->gen_color, 4, tile->gen_color);
            if (!BKE_image_fill_tile(new_image, tile)) {
              BKE_report(op->reports, RPT_ERROR, "Cannot allocate UDIM tile");
              return OPERATOR_CANCELLED;
            }
          }
        }
      }
      if (!new_image || !multiresbake_batch_image_valid(*new_image)) {
        BKE_reportf(op->reports, RPT_ERROR, "Cannot allocate image for %s", input.image_suffix);
        return OPERATOR_CANCELLED;
      }
    }
    MultiresBakeRender pass;
    pass.type = input.type;
    pass.displacement_space = input.space;
    pass.use_low_resolution_mesh = !input.lowres_property ||
                                   RNA_boolean_get(op->ptr, input.lowres_property);
    pass.bake_margin = scene->r.bake.margin;
    pass.bake_margin_type = input.type == R_BAKE_NORMALS ?
                                R_BAKE_EXTEND : eBakeMarginType(scene->r.bake.margin_type);
    Set<Image *> pass_images;
    for (int slot = 0; slot < slot_count; slot++) {
      Image *image = nullptr;
      if (used_slots.contains(slot)) {
        image = new_targets ? new_image : multiresbake_named_image(*object, slot, node_name.c_str());
        if (!image || all_images.contains(image) ||
            (!pass_images.contains(image) && !multiresbake_batch_image_valid(*image)))
        {
          BKE_reportf(op->reports, RPT_ERROR,
                      "Invalid or shared destination '%s' in material slot %d",
                      node_name.c_str(), slot + 1);
          return OPERATOR_CANCELLED;
        }
        if (validate_existing_tiles) {
          for (const int tile : slot_tiles[slot]) {
            if ((image->source == IMA_SRC_TILED && !BKE_image_get_tile(image, tile)) ||
                (image->source != IMA_SRC_TILED && tile != 1001)) {
              BKE_reportf(op->reports, RPT_ERROR,
                          "Missing UDIM %d for %s in material slot %d",
                          tile, input.image_suffix, slot + 1);
              return OPERATOR_CANCELLED;
            }
          }
        }
        pass_images.add(image);
      }
      pass.ob_image.append(image);
    }
    for (Image *image : pass_images) {
      all_images.add(image);
    }
    passes.append(std::move(pass));
  }
  if (passes.is_empty()) {
    BKE_report(op->reports, RPT_ERROR, "Specify at least one map destination");
    return OPERATOR_CANCELLED;
  }
  if (!multiresbake_flush_selected(C, op)) {
    return OPERATOR_CANCELLED;
  }

  {
  MultipassBakeCapture capture;
  if (!capture.prepare(C, op, scene, object, geometry_uv, explicit_geometry_uv,
                       new_targets && RNA_boolean_get(op->ptr, "experimental_gui_fusion"), passes)) {
    return OPERATOR_CANCELLED;
  }

  if (cancellable) {
    if (!multipass_prepared_enqueue(C, op, scene, generated, passes.as_mutable_span())) {
      return OPERATOR_CANCELLED;
    }
    /* The properties popup may release its operator immediately. The WM job
     * is independent and can be canceled through the native job progress UI.
     * FINISHED here means enqueue succeeded, not that the image was baked. */
    BKE_report(op->reports, RPT_INFO,
               "Bake job started; cancel from job progress. Images are published only on success.");
    return OPERATOR_FINISHED;
  }

  /* Generated targets are independent and have a common tile layout.
   * Keep legacy named destinations in their original order. Group only
   * compatible resolutions; the renderer still owns semantic admission. */
  if (new_targets && RNA_boolean_get(op->ptr, "group_compatible_maps")) {
    const auto resolution_key = [](const MultiresBakeRender &pass) {
      for (const Image *image : pass.ob_image) {
        if (image && image->tiles.first) {
          const ImageTile *tile = static_cast<const ImageTile *>(image->tiles.first);
          return uint64_t(uint32_t(tile->gen_x)) << 32 | uint32_t(tile->gen_y);
        }
      }
      return uint64_t(0);
    };
    /* At most four maps: stable insertion by adjacent swaps avoids the
     * MSVC stable_sort temporary buffer for over-aligned render descriptors. */
    for (int i = 1; i < passes.size(); ++i) {
      for (int j = i; j > 0 && resolution_key(passes[j]) < resolution_key(passes[j - 1]); --j) {
        std::swap(passes[j], passes[j - 1]);
      }
    }
  }
  if (mixed_cancelled()) return OPERATOR_CANCELLED;
  phase = MixedPhase::Geometry;
  for (MultiresBakeRender &pass : passes) {
    pass.atomic_stop = &mixed_stop;
  }
  bool ok = false;
  bool consumed_detached = false;
  if (new_targets && passes.size() >= 2 &&
      RNA_boolean_get(op->ptr, "experimental_detached_group")) {
    if (!generated.can_publish()) return OPERATOR_CANCELLED;
    OwnedPreparedBake prepared(RE_multires_bake_prepare_group(passes.as_mutable_span()));
    if (mixed_cancelled() || !generated.can_publish()) return OPERATOR_CANCELLED;
    if (prepared) {
      /* From this point onward no native retry: a failed consumer may have
       * written staging buffers that must instead be discarded together. */
      consumed_detached = true;
      for (MultiresBakeRender &pass : passes) {
        pass.base_mesh = nullptr;
        pass.multires_modifier = nullptr;
        pass.shrinkwrap_depsgraph = nullptr;
        pass.shrinkwrap_object = nullptr;
        pass.shrinkwrap_modifier = nullptr;
      }
      std::fprintf(stderr, "[TITAN_DETACHED] route=prepared passes=%lld\n",
                   static_cast<long long>(passes.size()));
      ok = RE_multires_bake_prepared_group(passes.as_mutable_span(), *prepared);
    }
    else {
      std::fprintf(stderr, "[TITAN_DETACHED] route=native reason=prepare_refused\n");
    }
  }
  if (!consumed_detached && !mixed_cancelled()) {
    ok = RE_multires_bake_passes(passes.as_mutable_span());
  }
  if (!new_targets) {
    WM_event_add_notifier(C, NC_SCENE | ND_RENDER_RESULT, scene);
  }
  if (!ok || mixed_cancelled()) {
    BKE_report(op->reports, RPT_ERROR, new_targets ?
        "Multipass failed; new geometry images discarded" :
        "Multipass failed; earlier maps may have been updated");
    return OPERATOR_CANCELLED;
  }
  } /* Release evaluated cage and layer snapshot before color allocation. */
  /* Keep new geometry private until all color groups succeed. Existing
   * destinations are not transactional and may already contain new pixels. */
  if (new_targets && !generated.can_publish()) {
    BKE_report(op->reports, RPT_ERROR, "Geometry image ownership changed before publication");
    return OPERATOR_CANCELLED;
  }
  if (color_requested && !bake_color()) {
    BKE_report(op->reports, RPT_ERROR, new_targets ?
        "Polypaint failed; unpublished geometry images discarded" :
        "Polypaint failed; existing geometric outputs may have been updated");
    return OPERATOR_CANCELLED;
  }
  phase = MixedPhase::Publication;
  if (mixed_cancelled() || !transaction.can_publish(count) ||
      (new_targets && !generated.can_publish())) {
    BKE_report(op->reports, RPT_ERROR, "Multipass publication rejected; staged outputs discarded");
    return OPERATOR_CANCELLED;
  }
  /* Both journals have been checked before either changes ownership. */
  if (new_targets && !generated.publish()) {
    BKE_report(op->reports, RPT_ERROR, "Geometry publication rejected");
    return OPERATOR_CANCELLED;
  }
  transaction.adopt();
  transaction.notify(C);
  if (new_targets) {
    WM_event_add_notifier(C, NC_SCENE | ND_RENDER_RESULT, scene);
    if (insert_nodes) {
      struct AddedNode { bNodeTree *tree; bNode *node; };
      Vector<AddedNode> added;
      bool complete = true;
      for (bNodeTree *tree : target_trees) {
        float right = 0.0f;
        for (const bNode &node : tree->nodes) {
          right = std::max(right, node.location[0] + node.width);
        }
        int row = 0;
        for (Image *image : generated.images) {
          bNode *node = bke::node_add_static_node(C, *tree, SH_NODE_TEX_IMAGE);
          if (!node) {
            complete = false;
            break;
          }
          added.append({tree, node});
          node->id = &image->id;
          id_us_plus(&image->id);
          node->location[0] = right + 240.0f;
          node->location[1] = -320.0f * row++;
          node->flag &= ~NODE_SELECT;
          bke::node_tag_update_id(*node);
        }
        if (!complete) break;
      }
      if (!complete) {
        for (const AddedNode &entry : added) {
          bke::node_remove_node(generated.bmain, *entry.tree, *entry.node, true);
        }
        BKE_report(op->reports, RPT_WARNING,
                   "Node insertion rolled back; baked images remain available");
      }
      DEG_relations_tag_update(generated.bmain);
      WM_event_add_notifier(C, NC_NODE | NA_EDITED, nullptr);
    }
    WM_event_add_notifier(C, NC_ID | NA_ADDED, nullptr);
    BKE_report(op->reports, RPT_INFO,
               "Geometry images created; select them in the Image Editor and save or pack them");
  }
  phase = MixedPhase::Finished;
  return OPERATOR_FINISHED;
}

static void multiresbake_multipass_ui(bContext *C, wmOperator *op)
{
  Object *object = CTX_data_active_object(C);
  Mesh *mesh = object && object->type == OB_MESH ? id_cast<Mesh *>(object->data) : nullptr;
  PointerRNA mesh_ptr = mesh ? RNA_id_pointer_create(&mesh->id) : PointerRNA{};
  const auto uv_selector = [&](ui::Layout &layout, const char *property) {
    if (mesh) {
      layout.prop_search(op->ptr, property, &mesh_ptr, "uv_layers", std::nullopt, ICON_NONE);
    }
    else {
      layout.prop(op->ptr, property, UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
  };
  const auto color_selector = [&](ui::Layout &layout, const char *property) {
    if (mesh) {
      layout.prop_search(op->ptr, property, &mesh_ptr, "color_attributes", std::nullopt, ICON_NONE);
    }
    else {
      layout.prop(op->ptr, property, UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
  };
  ui::Layout &layout = *op->layout;
  layout.use_property_split_set(true);
  ui::Layout &geometry = layout.box();
  geometry.label("Geometry Maps", ICON_NONE);
  uv_selector(geometry, "geometry_uv_map");
  geometry.prop(op->ptr,"use_map_selection",UI_ITEM_NONE,std::nullopt,ICON_NONE);
  const bool selection = RNA_boolean_get(op->ptr, "use_map_selection");
  const bool create = selection && RNA_boolean_get(op->ptr, "create_new_images");
  if (!create) {
    geometry.prop(op->ptr, "protect_existing_images", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    geometry.label("Existing image writes cannot be rolled back", ICON_INFO);
  }
  if (selection) {
    geometry.prop(op->ptr, "create_new_images", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    if (create) {
      geometry.prop(op->ptr, "geometry_resolution", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      geometry.prop(op->ptr, "insert_image_nodes", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      geometry.prop(op->ptr, "group_compatible_maps", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      geometry.prop(op->ptr, "experimental_gui_fusion", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      geometry.prop(op->ptr, "experimental_detached_group", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      geometry.prop(op->ptr, "experimental_cancellable_job", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
    else {
      geometry.label("Existing images keep their dimensions", ICON_INFO);
    }
  }
  ui::Layout &table = geometry.column(true);
  table.use_property_split_set(false);
  ui::Layout &header = table.split(0.55f, true);
  header.label("Map", ICON_NONE);
  header.label(create ? "Resolution per tile" : "Image Node / Color Size", ICON_NONE);
  int selected_maps=0;
  for (const MultipassMapInput &input : multipass_map_inputs) {
    selected_maps += multipass_map_enabled(op,input) ? 1 : 0;
    ui::Layout &row = table.split(0.55f, true);
    if (selection) {
      row.prop(op->ptr, input.enabled_property, UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
    else {
      row.label(input.image_suffix, ICON_NONE);
    }
    ui::Layout &destination = row.row(true);
    destination.enabled_set(!selection || multipass_map_enabled(op, input));
    destination.prop(op->ptr, create ? input.resolution_property : input.node_property,
                     UI_ITEM_NONE, std::optional<StringRef>(""), ICON_NONE);
  }
  ui::Layout &color_row = table.split(0.55f, true);
  color_row.prop(op->ptr, "polypaint", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  ui::Layout &color_size = color_row.row(true);
  color_size.enabled_set(RNA_boolean_get(op->ptr, "polypaint"));
  color_size.prop(op->ptr, "polypaint_resolution", UI_ITEM_NONE, std::optional<StringRef>(""), ICON_NONE);
  if (RNA_boolean_get(op->ptr,"polypaint")) {
    ++selected_maps;
    const char *enabled_properties[] = {"polypaint_enabled_2", "polypaint_enabled_3", "polypaint_enabled_4"};
    const char *resolution_properties[] = {"polypaint_resolution_2", "polypaint_resolution_3", "polypaint_resolution_4"};
    for (int i=2;i<=4;++i) {
      const bool enabled = multipass_color_enabled(op,i);
      if (enabled) ++selected_maps;
      ui::Layout &row = table.split(0.55f,true);
      row.prop(op->ptr, enabled_properties[i-2], UI_ITEM_NONE, std::nullopt, ICON_NONE);
      ui::Layout &size = row.row(true);
      size.enabled_set(enabled);
      size.prop(op->ptr, resolution_properties[i-2], UI_ITEM_NONE, std::optional<StringRef>(""), ICON_NONE);
    }
  }
  const std::string map_summary=std::to_string(selected_maps)+" selected output maps";
  table.label(map_summary.c_str(),selected_maps ? ICON_INFO : ICON_ERROR);

  if (create) {
    geometry.prop(op->ptr, "auto_udim", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    if (RNA_boolean_get(op->ptr, "auto_udim")) {
      geometry.prop(op->ptr, "limit_udim_tiles", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      if (RNA_boolean_get(op->ptr, "limit_udim_tiles")) {
        geometry.prop(op->ptr, "udim_first", UI_ITEM_NONE, std::nullopt, ICON_NONE);
        geometry.prop(op->ptr, "udim_last", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      }
    }
    geometry.label("0 inherits default resolution; resolution is per tile", ICON_INFO);
  }
  if (mesh && object->mode == OB_MODE_OBJECT) {
    const bool limited = create && RNA_boolean_get(op->ptr, "auto_udim") &&
                         RNA_boolean_get(op->ptr, "limit_udim_tiles");
    multipass_uv_preview(geometry, *mesh,
                         multipass_resolve_uv(*mesh, RNA_string_get(op->ptr, "geometry_uv_map")),
                         limited, RNA_int_get(op->ptr, "udim_first"), RNA_int_get(op->ptr, "udim_last"));
  }
  else {
    geometry.label("Select a mesh in Object Mode to inspect UVs", ICON_INFO);
  }
  if (RNA_boolean_get(op->ptr, "polypaint")) {
    ui::Layout &color = layout.box();
    color.label("Polypaint Settings", ICON_INFO);
    color.prop(op->ptr, "polypaint_auto_udim", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    color.label("Tile preview uses cage triangles; color bake uses corner patches", ICON_INFO);
    color_selector(color, "polypaint_attribute");
    uv_selector(color, "polypaint_uv_map");
    if (mesh && object->mode == OB_MODE_OBJECT) {
      std::string requested_uv = RNA_string_get(op->ptr, "polypaint_uv_map");
      if (requested_uv.empty()) {
        requested_uv = RNA_string_get(op->ptr, "geometry_uv_map");
      }
      const bool manual_tile = !RNA_boolean_get(op->ptr, "polypaint_auto_udim");
      const int tile = RNA_int_get(op->ptr, "polypaint_tile");
      multipass_uv_preview(color, *mesh,
                           multipass_resolve_uv(*mesh, requested_uv),
                           manual_tile, manual_tile ? tile : 1001, manual_tile ? tile : 2000);
    }
    if (!RNA_boolean_get(op->ptr, "polypaint_auto_udim")) {
      color.prop(op->ptr, "polypaint_tile", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
    color.prop(op->ptr, "polypaint_samples", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    color.prop(op->ptr, "polypaint_margin", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    color.prop(op->ptr, "show_color_advanced", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    if (RNA_boolean_get(op->ptr, "show_color_advanced") ||
        multipass_color_enabled(op,2) || multipass_color_enabled(op,3) ||
        multipass_color_enabled(op,4)) {
      ui::Layout &color_2=color.column(true);
      color_2.label("Color output 2", ICON_NONE);
      color_2.enabled_set(multipass_color_enabled(op,2));
      color_selector(color_2, "polypaint_attribute_2");
      uv_selector(color_2, "polypaint_uv_map_2");
      if (!RNA_boolean_get(op->ptr, "polypaint_auto_udim")) {
        color_2.prop(op->ptr, "polypaint_tile_2", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      }
      color_2.prop(op->ptr, "polypaint_samples_2", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      color_2.prop(op->ptr, "polypaint_margin_2", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      ui::Layout &color_3=color.column(true);
      color_3.label("Color output 3", ICON_NONE);
      color_3.enabled_set(multipass_color_enabled(op,3));
      color_selector(color_3, "polypaint_attribute_3");
      uv_selector(color_3, "polypaint_uv_map_3");
      if (!RNA_boolean_get(op->ptr, "polypaint_auto_udim")) {
        color_3.prop(op->ptr, "polypaint_tile_3", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      }
      color_3.prop(op->ptr, "polypaint_samples_3", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      color_3.prop(op->ptr, "polypaint_margin_3", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      ui::Layout &color_4=color.column(true);
      color_4.label("Color output 4", ICON_NONE);
      color_4.enabled_set(multipass_color_enabled(op,4));
      color_selector(color_4, "polypaint_attribute_4");
      uv_selector(color_4, "polypaint_uv_map_4");
      if (!RNA_boolean_get(op->ptr, "polypaint_auto_udim")) {
        color_4.prop(op->ptr, "polypaint_tile_4", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      }
      color_4.prop(op->ptr, "polypaint_samples_4", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      color_4.prop(op->ptr, "polypaint_margin_4", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
  }
  layout.prop(op->ptr, "show_geometry_advanced", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  if (RNA_boolean_get(op->ptr, "show_geometry_advanced")) {
    layout.prop(op->ptr, "vector_tangent_lowres", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    layout.prop(op->ptr, "vector_object_lowres", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    layout.prop(op->ptr, "displacement_lowres", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }
}

static wmOperatorStatus multiresbake_multipass_invoke(bContext *C, wmOperator *op, const wmEvent *)
{
  if (!RNA_struct_property_is_set(op->ptr, "use_map_selection")) {
    bool named = false;
    bool explicit_maps = false;
    for (const MultipassMapInput &input : multipass_map_inputs) {
      const bool enabled = !RNA_string_get(op->ptr, input.node_property).empty();
      named |= enabled;
      if (RNA_struct_property_is_set(op->ptr, input.enabled_property)) {
        explicit_maps = true;
      }
      else {
        RNA_boolean_set(op->ptr, input.enabled_property, enabled);
      }
    }
    if (!named && !explicit_maps && !RNA_boolean_get(op->ptr, "polypaint")) {
      RNA_boolean_set(op->ptr, "bake_normal", true);
    }
    RNA_boolean_set(op->ptr, "use_map_selection", true);
    if (!RNA_struct_property_is_set(op->ptr, "create_new_images")) {
      RNA_boolean_set(op->ptr, "create_new_images", !named);
    }
  }
  /* Interactive new-image baking defaults to automatic UDIM. Preserve an
   * explicit caller override and the legacy EXEC_DEFAULT API default. */
  if (!RNA_struct_property_is_set(op->ptr, "auto_udim")) {
    RNA_boolean_set(op->ptr, "auto_udim", true);
  }
  if (!RNA_struct_property_is_set(op->ptr, "polypaint_auto_udim")) {
    RNA_boolean_set(op->ptr, "polypaint_auto_udim", true);
  }
  for (int i=2;i<=4;++i) {
    const std::string property="polypaint_enabled_"+std::to_string(i);
    if (!RNA_struct_property_is_set(op->ptr,property.c_str())) {
      RNA_boolean_set(op->ptr,property.c_str(),multipass_color_enabled(op,i));
    }
  }
  return WM_operator_props_dialog_popup(C, op, 560, "Bake Multires Multipass", "Bake", false,
                                        "Choose maps and destinations. Save or pack newly baked images.");
}

void OBJECT_OT_bake_multires_multipass(wmOperatorType *ot)
{
  ot->name = "Bake Multires Multipass";
  ot->description = "Bake multiple Multires maps from the same evaluated geometry to new or existing images";
  ot->idname = "OBJECT_OT_bake_multires_multipass";
  ot->exec = multiresbake_multipass_exec;
  ot->invoke = multiresbake_multipass_invoke;
  ot->ui = multiresbake_multipass_ui;
  RNA_def_boolean(ot->srna, "use_map_selection", false, "Explicit Map Selection",
                  "Select maps independently; disabled preserves legacy named-node calls");
  RNA_def_boolean(ot->srna, "create_new_images", false, "Create New Images",
                  "Create separate float data images without editing existing materials or nodes");
  RNA_def_boolean(ot->srna, "auto_udim", false, "Automatic UDIM",
                  "Create tiles from occupied triangles of the selected UV map");
  RNA_def_boolean(ot->srna, "limit_udim_tiles", false, "Limit UDIM Range",
                  "Bake only occupied tiles inside the selected inclusive range");
  RNA_def_int(ot->srna, "udim_first", 1001, 1001, 2000, "First Tile",
              "First allowed UDIM tile", 1001, 2000);
  RNA_def_int(ot->srna, "udim_last", 2000, 1001, 2000, "Last Tile",
              "Last allowed UDIM tile", 1001, 2000);
  RNA_def_string(ot->srna, "geometry_uv_map", nullptr, 256, "Geometry UV",
                 "Empty uses active UV; selection applies only to private bake cage");
  RNA_def_boolean(ot->srna, "experimental_gui_fusion", false, "Experimental Multipass Fusion",
                  "Allow guarded synchronous fusion for independent generated images");
  RNA_def_boolean(ot->srna, "experimental_detached_group", false, "Experimental Detached Group",
                  "Prepare shared geometry for two or more new maps; native fallback only before rasterization");
  RNA_def_boolean(ot->srna, "protect_existing_images", true, "Protect Existing Images",
                  "Reject writes to existing geometry images; disable only to allow legacy non-transactional baking");
  RNA_def_boolean(ot->srna, "experimental_cancellable_job", false, "Experimental Cancellable Job",
                  "New geometry maps without color or nodes; cancel rasterization from job progress after synchronous preparation");
  RNA_def_boolean(ot->srna, "group_compatible_maps", false, "Group Compatible Maps",
                  "Experimentally group independent generated maps by resolution");
  RNA_def_boolean(ot->srna, "insert_image_nodes", false, "Add Image Texture Nodes",
                  "Add unconnected nodes to editable used materials after successful bake");
  RNA_def_int(ot->srna, "geometry_resolution", 2048, 64, 16384, "Default Resolution",
              "Default square size for new geometry maps", 64, 16384);
  for (const MultipassMapInput &input : multipass_map_inputs) {
    RNA_def_boolean(ot->srna, input.enabled_property, false, input.image_suffix, "Bake this map");
    RNA_def_int(ot->srna, input.resolution_property, 0, 0, 16384, "Resolution",
                "Square image size in pixels; 0 inherits the default", 0, 16384);
  }
  RNA_def_boolean(ot->srna, "show_color_advanced", false, "Additional Color Outputs", "Show additional color output settings");
  RNA_def_boolean(ot->srna, "show_geometry_advanced", false, "Advanced Geometry Settings", "Show reference options");
  ot->poll = ED_operator_object_active;
  RNA_def_boolean(ot->srna, "polypaint", false, "Polypaint", "Bake independent color outputs");
  RNA_def_string(ot->srna, "polypaint_attribute", nullptr, 256, "Color Attribute", "Empty uses active attribute");
  /* RNA retains identifier and UI strings; use static storage, not temporary std::string. */
  RNA_def_boolean(ot->srna, "polypaint_enabled_2", false, "Bake Color 2", "Enable this secondary color output");
  RNA_def_boolean(ot->srna, "polypaint_enabled_3", false, "Bake Color 3", "Enable this secondary color output");
  RNA_def_boolean(ot->srna, "polypaint_enabled_4", false, "Bake Color 4", "Enable this secondary color output");
  RNA_def_string(ot->srna, "polypaint_attribute_2", nullptr, 256, "Color Attribute 2", "Optional");
  RNA_def_string(ot->srna, "polypaint_attribute_3", nullptr, 256, "Color Attribute 3", "Optional");
  RNA_def_string(ot->srna, "polypaint_attribute_4", nullptr, 256, "Color Attribute 4", "Optional");
  RNA_def_string(ot->srna, "polypaint_uv_map", nullptr, 256, "Color UV Map", "Empty uses active UV");
  RNA_def_int(ot->srna, "polypaint_resolution", 2048, 64, 16384, "Color Resolution", "", 64, 16384);
  RNA_def_boolean(ot->srna, "polypaint_auto_udim", false, "Automatic Color UDIM",
                  "Bake occupied tiles into one native tiled image per color attribute");
  RNA_def_int(ot->srna, "polypaint_tile", 1001, 1001, 2000, "Color Tile", "", 1001, 1100);
  RNA_def_int(ot->srna, "polypaint_samples", 2, 1, 4, "Color Samples", "", 1, 4);
  RNA_def_int(ot->srna, "polypaint_margin", 8, 0, 64, "Color Margin", "", 0, 32);
  RNA_def_int(ot->srna, "polypaint_resolution_2", -1, -1, 16384, "Color resolution 2", "-1 inherits group setting", -1, 16384);
  RNA_def_int(ot->srna, "polypaint_samples_2", -1, -1, 4, "Color samples 2", "-1 inherits group setting", -1, 4);
  RNA_def_int(ot->srna, "polypaint_margin_2", -1, -1, 64, "Color margin 2", "-1 inherits group setting", -1, 64);
  RNA_def_int(ot->srna, "polypaint_resolution_3", -1, -1, 16384, "Color resolution 3", "-1 inherits group setting", -1, 16384);
  RNA_def_int(ot->srna, "polypaint_samples_3", -1, -1, 4, "Color samples 3", "-1 inherits group setting", -1, 4);
  RNA_def_int(ot->srna, "polypaint_margin_3", -1, -1, 64, "Color margin 3", "-1 inherits group setting", -1, 64);
  RNA_def_int(ot->srna, "polypaint_resolution_4", -1, -1, 16384, "Color resolution 4", "-1 inherits group setting", -1, 16384);
  RNA_def_int(ot->srna, "polypaint_samples_4", -1, -1, 4, "Color samples 4", "-1 inherits group setting", -1, 4);
  RNA_def_int(ot->srna, "polypaint_margin_4", -1, -1, 64, "Color margin 4", "-1 inherits group setting", -1, 64);
  RNA_def_string(ot->srna, "polypaint_uv_map_2", nullptr, 256, "Color UV 2", "Empty inherits group UV");
  RNA_def_int(ot->srna, "polypaint_tile_2", -1, -1, 2000, "Color Tile 2", "-1 inherits group tile", -1, 2000);
  RNA_def_string(ot->srna, "polypaint_uv_map_3", nullptr, 256, "Color UV 3", "Empty inherits group UV");
  RNA_def_int(ot->srna, "polypaint_tile_3", -1, -1, 2000, "Color Tile 3", "-1 inherits group tile", -1, 2000);
  RNA_def_string(ot->srna, "polypaint_uv_map_4", nullptr, 256, "Color UV 4", "Empty inherits group UV");
  RNA_def_int(ot->srna, "polypaint_tile_4", -1, -1, 2000, "Color Tile 4", "-1 inherits group tile", -1, 2000);
  RNA_def_string(ot->srna, "normal_node", nullptr, 64, "Normal Node", "Image Texture node name in each used material (blank skips map)");
  RNA_def_string(ot->srna, "vector_tangent_node", nullptr, 64, "Tangent Vector Node", "Image Texture node name in each used material (blank skips map)");
  RNA_def_boolean(ot->srna, "vector_tangent_lowres", false, "Tangent Vector Low Resolution", "Use low-resolution reference for tangent vector displacement");
  RNA_def_string(ot->srna, "vector_object_node", nullptr, 64, "Object Vector Node", "Image Texture node name in each used material (blank skips map)");
  RNA_def_boolean(ot->srna, "vector_object_lowres", true, "Object Vector Low Resolution", "Use low-resolution reference for object vector displacement");
  RNA_def_string(ot->srna, "displacement_node", nullptr, 64, "Displacement Node", "Image Texture node name in each used material (blank skips map)");
  RNA_def_boolean(ot->srna, "displacement_lowres", false, "Displacement Low Resolution", "Use low-resolution reference for scalar displacement");
}

void OBJECT_OT_bake_image(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Bake";
  ot->description = "Bake image textures of selected objects";
  ot->idname = "OBJECT_OT_bake_image";

  /* API callbacks. */
  ot->exec = bake_image_exec;
  ot->invoke = objects_bake_render_invoke;
  ot->modal = objects_bake_render_modal;
  ot->poll = ED_operator_object_active;
}

}  // namespace blender::ed::object
