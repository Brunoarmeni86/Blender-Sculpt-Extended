/* SPDX-FileCopyrightText: 2007 by Nicholas Bishop. All rights reserved.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

/** \file
 * \ingroup bke
 */

#include <string>

#include "BLI_array.hh"
#include "BLI_enum_flags.hh"
#include "BLI_function_ref.hh"
#include "BLI_math_matrix_types.hh"

namespace blender {

struct Depsgraph;
struct Main;
struct Key;
struct KeyBlock;
namespace bke::shape_key_value_transaction {
enum class Outcome;
}
struct MDisps;
struct Mesh;
struct ModifierData;
struct MultiresModifierData;
struct Object;
struct ReportList;
struct Scene;
struct SubdivCCG;
struct Tex;
namespace bke::subdiv {
struct Settings;
struct Subdiv;
struct ToMeshSettings;
}  // namespace bke::subdiv

enum MultiresModifiedFlags {
  /* indicates the grids have been sculpted on, so MDisps
   * have to be updated */
  MULTIRES_COORDS_MODIFIED = 1,
  /* indicates elements have been hidden or unhidden */
  MULTIRES_HIDDEN_MODIFIED = 2,
  /* Mask edits need persistence without reshaping untouched positions. */
  MULTIRES_MASK_MODIFIED = 4,
};

/**
 * Delete mesh mdisps and grid paint masks.
 */
void multires_customdata_delete(Mesh *mesh);

void multires_set_tot_level(Object *ob, MultiresModifierData *mmd, int lvl);

void multires_mark_as_modified(Depsgraph *depsgraph, Object *object, MultiresModifiedFlags flags);

/** False preserves pending sculpt data; callers must not discard the session.
 * r_local_surface_preserved is true only after a successful local top-level
 * layer publication that leaves the live CCG surface untouched. All other
 * paths, including no-op, native-base and global commits, leave it false. */
bool multires_flush_sculpt_updates(Object *object, bool *r_local_surface_preserved = nullptr);
/** Test-only under-seeded regional Shadow plan. Never use as a publication footprint. */
bool multires_region_expansion_probe_t1533(Object &object, int seed_grid, int expected_grid);
/** Copy only mask grids from an evaluated CCG to the original mesh. */
bool multires_flush_mask_updates(const SubdivCCG &ccg, Mesh &mesh, int level);
bool multires_flush_mask_brush_updates(Object &object);
/** Publish pending visibility and masks without reshaping geometry; fail closed on unsupported layouts. */
bool multires_flush_visibility_for_extract(Object &object);
bool multires_mask_fill_base(Object &object, float value, bool invert = false);
/** Validate current point mask and allocated grid descriptors before a
 * synchronous base-mask publication. Does not acquire writable storage. */
bool multires_mask_sync_from_base_preflight(const Mesh &mesh, int level);
bool multires_mask_sync_from_base(Mesh &mesh, int level);
bool multires_mask_sync_to_base(Mesh &mesh);
bool multires_force_sculpt_rebuild(Object *object);
/** Read-only admission for the experimental uncorrected Multires symmetry
 * preview. Pending edits must be recorded separately; a refused transfer
 * must not implicitly publish an earlier stroke. */
bool multires_symmetry_legacy_ready(Object &object,
                                   const MultiresModifierData &mmd,
                                   bool base_surface,
                                   std::string &error);
/** Recheck clean admission under the existing optional native boundary,
 * transfer and retire derived view without a second implicit flush. */
bool multires_symmetry_legacy_transfer(Object &object,
                                      const MultiresModifierData &mmd,
                                      const float3 &origin,
                                      const float3 &normal,
                                      float tolerance,
                                      float source_sign,
                                      bool respect_mask,
                                      bool base_surface,
                                      std::string &error);
/** Disposable corrected fixture terminal callback. Called synchronously
 * only after exact candidate publication and before releasing old escrow.
 * False permits rollback; true means the native MemFile step is terminal. */
using MultiresSymmetryUndoTerminal = FunctionRef<bool()>;
/** Clean idle corrected-symmetry rehearsal. Original publication and the
 * optional terminal Undo callback are restricted to disposable fixtures. */
bool multires_symmetry_private_exchange_probe(Object &object,
                                               const MultiresModifierData &mmd,
                                               const float3 &origin,
                                               const float3 &normal,
                                               float tolerance,
                                               float source_sign,
                                               bool respect_mask,
                                               std::string &error,
                                               Depsgraph *depsgraph = nullptr,
                                               Main *bmain = nullptr,
                                               const MultiresSymmetryUndoTerminal *terminal = nullptr);
/** Pointer-free full payload/view witness for bounded native Undo/Redo/IO tests. */
bool multires_symmetry_logical_snapshot_probe(Object &object, const char *path);
/** Disposable RC2 clean corrected CCG rebuild diagnostic, never a writer. */
bool multires_rc2_clean_rebuild_probe(Object &object, Depsgraph &depsgraph, Main &bmain);
/** Disposable RC2 channel fixture seed or logical persistent snapshot. */
bool multires_rc2_channels_probe(Object &object, bool seed);
/** Disposable original slot exchange/restore with the real old CCG still alive. */
/** Process-local disposable target activation; not a publication lease. */
bool multires_rc2_live_target_active();
bool multires_rc2_original_rehearsal(Object &object,
                                    Depsgraph *depsgraph = nullptr,
                                    Main *bmain = nullptr);
/** Original Sculpt owner only. Hold the native diagnostic mutation boundary
 * through old-composition flush, local preparation and global fallback.
 * The caller resolves the complete Main owner set and owns the session lifetime. */
bke::shape_key_value_transaction::Outcome multires_try_set_shape_key_value(
    Object &object, Key &key, KeyBlock &key_block, float target, bool allow_local);
/** Admit a level transition before mask synchronization; no geometry tag on refusal. */
bool multires_try_set_sculpt_level(Object &object, MultiresModifierData &mmd, int level);

/** Runtime quarantine after an unverified regional rollback. Mesh identity
 * is original session UID; serialization is conservatively process-wide.
 * No reset until an independent recovery procedure is implemented. */
/** Main-thread admission of new Sculpt writers before setup/Undo. Uses
 * the existing recovery quarantine and optional T1539 gate. Not a lease
 * for modal or worker access. */
bool multires_sculpt_writer_entry_admitted(Object &object);
bool multires_publication_recovery_required(const Mesh &mesh);
bool multires_publication_recovery_required(const Object &object);
bool multires_publication_serialization_blocked();

/**
 * Re-evaluate the existing Sculpt SubdivCCG after a Sculpt Layer stack
 * change without destroying the PBVH.
 */
bool multires_refresh_sculpt_ccg(Object *object, MultiresModifierData *mmd);
/** Commit a new external path and invalidate resident displacement on admission. */
bool multires_force_external_reload(Object *object, const char *filepath);

/** Value snapshot for a single evaluation. Texture ID remains a graph-owned
 * borrow; this is not a lifetime pin. UV channel is resolved once from the
 * actual input mesh, rather than rebuilding the UV name list per sample.
 * The evaluator must be rebound if any relevant input or texture changes. */
struct MultiresTextureEvaluation {
  Tex *texture = nullptr;
  float strength = 0.0f;
  float midlevel = 0.5f;
  int mapping = 0;
  int uv_channel = -1;
  bool active = false;
  bool matches(const MultiresTextureEvaluation &other) const
  {
    return texture == other.texture && strength == other.strength &&
           midlevel == other.midlevel && mapping == other.mapping &&
           uv_channel == other.uv_channel && active == other.active;
  }
};
MultiresTextureEvaluation multires_texture_evaluation(const Mesh &mesh,
                                                       const MultiresModifierData &mmd);
float multires_texture_displacement_sample(const MultiresTextureEvaluation &binding,
                                           bke::subdiv::Subdiv &subdiv,
                                           int ptex_face_index,
                                           float u,
                                           float v,
                                           const float4x4 *mapping_matrix = nullptr);
/** Evaluate optional procedural texture displacement in Multires tangent-normal direction. */
float multires_texture_displacement_sample(const Mesh &mesh,
                                           bke::subdiv::Subdiv &subdiv,
                                           const MultiresModifierData &mmd,
                                           int ptex_face_index,
                                           float u,
                                           float v,
                                           const float4x4 *mapping_matrix = nullptr);
/** Texture coordinates transform, cached once per evaluation/bake. Mapping:
 * 0 UV (legacy), 1 local, 2 global, 3 reference object/bone. */
float4x4 multires_texture_mapping_matrix(const MultiresModifierData &mmd,
                                        const Object &object,
                                        const Object *map_object = nullptr);


/**
 * Reset the multi-res levels to match the number of mdisps.
 */
void multiresModifier_set_levels_from_disps(MultiresModifierData *mmd, Object *ob);

enum class MultiresFlags : uint8_t {
  UseLocalMMD = 1,
  UseRenderParams = 2,
  AllocPaintMask = 4,
  IgnoreSimplify = 8,
};
ENUM_OPERATORS(MultiresFlags);

MultiresModifierData *find_multires_modifier_before(Scene *scene, ModifierData *lastmd);
/**
 * used for applying scale on mdisps layer and syncing subdivide levels when joining objects.
 * \param use_first: return first multi-res modifier if all multi-res'es are disabled.
 */
MultiresModifierData *get_multires_modifier(Scene *scene, Object *ob, bool use_first);
int multires_get_level(const Scene *scene,
                       const Object *ob,
                       const MultiresModifierData *mmd,
                       bool render,
                       bool ignore_simplify);

/**
 * Creates mesh with multi-res modifier applied on current object's deform mesh.
 */
Mesh *BKE_multires_create_mesh(Depsgraph *depsgraph, Object *object, MultiresModifierData *mmd);

/**
 * Get coordinates of a deformed base mesh which is an input to the given multi-res modifier.
 * \note The modifiers will be re-evaluated.
 */
Array<float3> BKE_multires_create_deformed_base_mesh_vert_coords(Depsgraph *depsgraph,
                                                                 Object *object,
                                                                 MultiresModifierData *mmd);

/**
 * \param direction: 1 for delete higher, 0 for lower (not implemented yet).
 */
void multiresModifier_del_levels(MultiresModifierData *mmd,
                                 Scene *scene,
                                 Object *object,
                                 int direction);

enum class ApplyBaseMode : int8_t {
  Base,
  ForSubdivision,
};

/**
 * Use when un-subdivide has *partial* success,
 * report issues to the user as warnings since an "error" implies
 * failure which is handled separately.
 */
struct MultiresUnsubdivideInfo {
  /** When over zero report that some data was not preserved. */
  int unsupported_grid_count = 0;
};

/** Object-mode prototype. Returns an error message, or nullptr on success. */
const char *multiresModifier_conform_layers(Object *object,
                                           MultiresModifierData *mmd,
                                           bool include_visible_layers);

void multiresModifier_base_apply(Depsgraph *depsgraph,
                                 Object *object,
                                 MultiresModifierData *mmd,
                                 ApplyBaseMode mode);
int multiresModifier_rebuild_subdiv(Depsgraph *depsgraph,
                                    Object *object,
                                    MultiresModifierData *mmd,
                                    int rebuild_limit,
                                    bool switch_view_to_lower_level,
                                    MultiresUnsubdivideInfo &info);

void multiresModifier_unsubdivide_report_if_needed(const MultiresUnsubdivideInfo &info,
                                                   ReportList *reports);

/**
 * If `ob_src` and `ob_dst` both have multi-res modifiers,
 * synchronize them such that `ob_dst` has the same total number of levels as `ob_src`.
 */
void multiresModifier_sync_levels_ex(Object *ob_dst,
                                     const MultiresModifierData *mmd_src,
                                     MultiresModifierData *mmd_dst);

void multires_stitch_grids(Object *);

void multiresModifier_scale_disp(Depsgraph *depsgraph, Scene *scene, Object *ob);
void multiresModifier_prepare_join(Depsgraph *depsgraph, Scene *scene, Object *ob, Object *to_ob);

int multires_mdisp_corners(const MDisps *s);

/**
 * Update multi-res data after topology changing.
 */
void multires_topology_changed(Mesh *mesh);

/**
 * Makes sure data from an external file is fully read.
 *
 * Since the multi-res data files only contain displacement vectors without knowledge about
 * subdivision level some extra work is needed. Namely make is to all displacement grids have
 * proper level and number of displacement vectors set.
 */
void multires_ensure_external_read(Mesh *mesh, int top_level);
void multiresModifier_ensure_external_read(Mesh *mesh, const MultiresModifierData *mmd);

/**** interpolation stuff ****/
/* Adapted from `sculptmode.c` */

void old_mdisps_bilinear(float out[3], float (*disps)[3], int st, float u, float v);

/* Reshaping, define in multires_reshape.cc */
/**
 * Returns truth on success, false otherwise.
 *
 * This function might fail in cases like source and destination not having
 * matched amount of vertices.
 */
bool multiresModifier_reshapeFromObject(Depsgraph *depsgraph,
                                        MultiresModifierData *mmd,
                                        Object *dst,
                                        Object *src);
bool multiresModifier_reshapeFromDeformModifier(Depsgraph *depsgraph,
                                                Object *ob,
                                                MultiresModifierData *mmd,
                                                ModifierData *deform_md);
bool multiresModifier_reshapeFromCCG(int tot_level, Mesh *coarse_mesh, SubdivCCG *subdiv_ccg);
/** Only for an exclusively owned disposable evaluation copy. On failure discard
 * the entire scratch mesh; never retry against its partially written payload. */
bool multiresModifier_reshapeFromCCG_disposable(int tot_level, Mesh &scratch, SubdivCCG &ccg);

/** Preserve native and Sculpt Layer displacement when Edit Mode separation
 * changes the Multires limit-surface tangent frames at the new boundary.
 * discardable_destination is exclusively for independently owned, detached
 * candidates that the caller destroys on ANY error (including partial writes).
 * The default live-object path always validates before writing. */
const char *multiresModifier_rebaseAfterSeparate(Object *source,
                                                 MultiresModifierData *source_mmd,
                                                 Object *destination,
                                                 MultiresModifierData *destination_mmd,
                                                 bool discardable_destination = false,
                                                 int fail_after_grid = 0);

namespace bke::multires_layer_residual {
class SeparateAllocationLedger;
class SeparateOwnedPages;
}

/* Detached pair only. On any refusal the caller must discard both candidates
 * through their ledger; this entry point does not publish ownership. */
const char *multiresModifier_rebaseAfterSeparateManaged(
    Object *source, MultiresModifierData *source_mmd,
    Object *destination, MultiresModifierData *destination_mmd,
    const MultiresModifierData &peer,
    bke::multires_layer_residual::SeparateAllocationLedger &ledger,
    const bke::multires_layer_residual::SeparateOwnedPages &protected_pages);

/* Subdivide multi-res displacement once. */

enum class MultiresSubdivideModeType : int8_t {
  CatmullClark,
  Simple,
  Linear,
};

void multiresModifier_subdivide(Object *object,
                                MultiresModifierData *mmd,
                                MultiresSubdivideModeType mode);
void multires_subdivide_create_tangent_displacement_linear_grids(Object *object,
                                                                 MultiresModifierData *mmd);
/* Initialize L1 on a detached work mesh and modifier, never a live owner. */
bool multires_subdivide_initialize_linear_scratch(Object *object, MultiresModifierData *mmd);

/**
 * Subdivide displacement to the given level.
 * If level is lower than the current top level nothing happens.
 */
void multiresModifier_subdivide_to_level(Object *object,
                                         MultiresModifierData *mmd,
                                         int top_level,
                                         MultiresSubdivideModeType mode);

/* Subdivision integration, defined in multires_subdiv.cc */

void BKE_multires_subdiv_settings_init(bke::subdiv::Settings *settings,
                                       const MultiresModifierData *mmd);

/* TODO(sergey): Replace this set of boolean flags with bitmask. */
void BKE_multires_subdiv_mesh_settings_init(bke::subdiv::ToMeshSettings *mesh_settings,
                                            const Scene *scene,
                                            const Object *object,
                                            const MultiresModifierData *mmd,
                                            bool use_render_params,
                                            bool ignore_simplify,
                                            bool ignore_control_edges);

/* General helpers. */

/**
 * For a given partial derivatives of a PTEX face get tangent matrix for displacement.
 *
 * Corner needs to be known to properly "rotate" partial derivatives when the
 * matrix is being constructed for quad. For non-quad the corner is to be set to 0.
 */
BLI_INLINE void BKE_multires_construct_tangent_matrix(float3x3 &tangent_matrix,
                                                      const float3 &dPdu,
                                                      const float3 &dPdv,
                                                      int corner);

/* Versioning. */

/**
 * Convert displacement which is stored for simply-subdivided mesh to a Catmull-Clark
 * subdivided mesh.
 */
void multires_do_versions_simple_to_catmull_clark(Object *object, MultiresModifierData *mmd);

}  // namespace blender

#include "intern/multires_inline.hh"  // IWYU pragma: export
