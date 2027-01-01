/* SPDX-FileCopyrightText: 2010 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup render
 */

#pragma once

#include <atomic>

#include "DNA_scene_types.h"

#include "BLI_math_matrix_types.hh"
#include "BLI_set.hh"
#include "BLI_span.hh"
#include "BLI_vector.hh"

#include "RE_pipeline.h"

namespace blender {

struct Image;
struct Mesh;
struct Depsgraph;
struct Object;
struct MultiresBakeRender;
struct MultiresModifierData;
struct MultiresBakePrepared;

struct MultiresBakeRender {
  /* Base mesh at the input of the multiresolution modifier and data of the modifier which is being
   * baked. */
  Mesh *base_mesh = nullptr;
  MultiresModifierData *multires_modifier = nullptr;
  /* Frozen at operator admission; never query scene transforms from raster workers. */
  float4x4 texture_mapping_matrix = float4x4::identity();
  /* Optional synchronous live projection context. Never retained by worker jobs. */
  Depsgraph *shrinkwrap_depsgraph = nullptr;
  Object *shrinkwrap_object = nullptr;
  const MultiresModifierData *shrinkwrap_modifier = nullptr;

  int bake_margin = 0;
  eBakeMarginType bake_margin_type = R_BAKE_ADJACENT_FACES;
  eBakeType type = R_BAKE_NORMALS;
  eBakeSpace displacement_space = R_BAKE_SPACE_OBJECT;

  /* Use low-resolution mesh when baking displacement maps.
   * When true displacement is calculated between the final position in the SubdivCCG and the
   * corresponding location on the base mesh.
   * When false displacement is calculated between the final position in the SubdivCCG and the
   * multiresolution modifier calculated at the bake level, further subdivided (without adding
   * displacement) to the final multi-resolution level. */
  bool use_low_resolution_mesh = false;

  /* Material aligned image array (for per-face bake image), */
  Vector<Image *> ob_image;

  Set<Image *> images;

  /* Optional invocation-owned clear ledger. Null preserves existing pixels.
   * Shared by sequential object passes so a common image is cleared once. */
  Set<Image *> *cleared_images = nullptr;

  int num_total_objects = 0;
  int num_baked_objects = 0;

  /* Explicit synchronous editor contract: no concurrent geometry edits. */
  bool synchronous_editor_fusion = false;

  /* Optional invocation-owned atomic cancellation, valid through worker join. */
  const std::atomic<bool> *atomic_stop = nullptr;
  bool *stop = nullptr;
  bool *do_update = nullptr;
  float *progress = nullptr;
};

/** Prepare a single detached geometry payload without touching output images.
 * Caller must serialize source evaluation on the owning thread. Initially
 * requires an owned bake-level mesh (subdivided, composed or projected).
 * Returns null on refusal. Output image lifetime is still caller-owned. */
MultiresBakePrepared *RE_multires_bake_prepare(MultiresBakeRender &bake);
/** Consume at most once, using the same map kind, space and reference mode.
 * Geometry source pointers must be null; no graph access is needed. */
bool RE_multires_bake_prepared(MultiresBakeRender &bake, MultiresBakePrepared &prepared);
/** Experimental homogeneous batch, 2–8 passes. Prepare on the source
 * owning thread. Consume once with detached source pointers and disjoint
 * output images. Caller owns output lifetime and rollback on failure. */
MultiresBakePrepared *RE_multires_bake_prepare_group(MutableSpan<MultiresBakeRender> passes);
bool RE_multires_bake_prepared_group(MutableSpan<MultiresBakeRender> passes,
                                     MultiresBakePrepared &prepared);
void RE_multires_bake_prepared_free(MultiresBakePrepared *prepared);

/** Ordinary sources retain their normal path. Corrected Axis/Low sources
 * require the explicitly bounded background L0 experiment; this is only
 * scope admission, not storage or numerical certification. */
bool RE_multires_bake_source_supported(const MultiresModifierData &mmd);

/** False if the native bake surface could not be prepared. */
bool RE_multires_bake_images(MultiresBakeRender &bake);

/** Synchronous, invocation-local multipass backend (maximum eight passes).
 * All passes must use the same immutable source mesh and modifier, with
 * disjoint output images across passes. Caller owns source/output lifetime
 * and exclusion of concurrent edits. Clears only when a clear ledger is supplied;
 * does not roll back images;
 * false may mean earlier passes completed. No cross-call cache. */
bool RE_multires_bake_passes(MutableSpan<MultiresBakeRender> passes);

/** Optional synchronous color phase, owned by the editor caller.
 * Preflight must not write images. Execute must preserve native color coverage.
 * No rollback of already completed geometry passes is implied. */
struct MultiresBakeColorPhase {
  void *user_data = nullptr;
  bool (*preflight)(void *) = nullptr;
  bool (*execute)(void *) = nullptr;
};
struct MultiresBakeMixedResult {
  bool admitted = false;
  bool geometry_completed = false;
  bool color_completed = false;
};
MultiresBakeMixedResult RE_multires_bake_mixed(
    MutableSpan<MultiresBakeRender> geometry, const MultiresBakeColorPhase *color);

}  // namespace blender
