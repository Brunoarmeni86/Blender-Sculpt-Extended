#include "BLI_bit_vector.hh"
/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "BLI_array.hh"
#include "BLI_span.hh"
#include "BLI_function_ref.hh"
#include "BLI_vector.hh"
#include "BLI_math_vector_types.hh"
#include "BKE_multires_owner_registry.hh"

/** \file
 * \ingroup bke
 */

namespace blender {

struct Depsgraph;
struct Mesh;
struct SubdivCCG;
struct Object;
struct Key;
struct KeyBlock;
struct MultiresModifierData;
struct MultiresSculptLayer;
struct MultiresLayerResidualStage;
struct MultiresLayerAxisStage;
struct MultiresColorGrid;
struct MultiresFaceSetGrid;

namespace bke::subdiv {
struct Subdiv;
struct ToMeshSettings;
}

namespace bke::multires_layer_residual {
class SeparateOwnedPages;
class SeparateAllocationLedger;
struct SeparateCorrectionPlan;
}

namespace bke::multires_transaction {
struct NativeLayerExchange;
}
namespace bke::multires_journal {
class UnboundNativeBoundary;
}

namespace bke::multires_layers {

/* Detached pair preparation only. The ledger owns retained HIGH tokens;
 * callers must disarm both candidates before disposal. Not a publish gate. */
bool copy_separate_managed_pair(
    MultiresModifierData &first, MultiresModifierData &second,
    const MultiresModifierData &source,
    const std::vector<int> &first_ids, const std::vector<int> &second_ids,
    bool omit_corrections,
    const multires_layer_residual::SeparateOwnedPages &protected_pages,
    multires_layer_residual::SeparateAllocationLedger &ledger,
    Mesh *first_mesh, Mesh *second_mesh);
bool separate_retained_mesh_pair_valid(
    const Mesh &first, const Mesh &second,
    const multires_layer_residual::SeparateOwnedPages &protected_pages,
    const multires_layer_residual::SeparateAllocationLedger &ledger);
bool separate_retained_channel_subset_matches(
    const Mesh &source_mesh, const MultiresModifierData &source,
    const Mesh &child_mesh, const MultiresModifierData &child,
    const multires_layer_residual::SeparateAllocationLedger &ledger);
bool separate_rebased_payload_equal(
    const Mesh &reference_mesh, const MultiresModifierData &reference,
    const Mesh &candidate_mesh, const MultiresModifierData &candidate);
bool separate_mixed_runtime_probe(
    MultiresModifierData &first, MultiresModifierData &second,
    multires_layer_residual::SeparateAllocationLedger &ledger,
    const multires_layer_residual::SeparateOwnedPages &protected_pages);
bool separate_managed_pair_provenance_valid(
    const MultiresModifierData &first, const MultiresModifierData &second,
    const multires_layer_residual::SeparateAllocationLedger &ledger);

/** Diagnostic only: read persistent descriptors, not evaluated CCG buffers.
 * Logical payload bytes exclude allocator metadata and bitmap padding. */
multires_owner::Inventory inspect_storage(const MultiresModifierData &mmd,
                                          const Mesh &mesh,
                                          bool strict_extents = false);


/** Read-only correction/topological mirror witness. No evaluator or publication authority. */
bool symmetry_correction_preflight(const Object &object,
                                   const Mesh &mesh,
                                   const MultiresModifierData &mmd,
                                   const float3 &origin,
                                   const float3 &normal,
                                   float tolerance,
                                   float source_sign,
                                   bool respect_mask,
                                   bool base_surface,
                                   std::string &error);

/* Synchronous, independent pre-store byte oracle for the proposed active
 * layer. The caller owns its snapshots until the disposable adapter returns. */
using SymmetryPublicationPayloadWitness = FunctionRef<bool(const MultiresSculptLayer &)>;

/* Only a disposable original-owner adapter can consume the still-bound
 * exchange. The four spans are the clean and proposed surface oracles. */
using SymmetryPublicationProbe = FunctionRef<bool(multires_transaction::NativeLayerExchange &,
                                                  Span<float3>,
                                                  Span<float3>,
                                                  Span<float3>,
                                                  Span<float3>,
                                                  const SymmetryPublicationPayloadWitness &)>;

/** Reversible original-slot diagnostic. The native disposable adapter owns
 * the clean session and diagnostic boundary; never a permanent commit. */
bool symmetry_correction_original_rehearsal(Object &object,
                                            Mesh &mesh,
                                            MultiresModifierData &mmd,
                                            const SubdivCCG &ccg,
                                            const float3 &origin,
                                            const float3 &normal,
                                            float tolerance,
                                            float source_sign,
                                            bool respect_mask,
                                            std::string &error,
                                            const multires_journal::UnboundNativeBoundary &boundary,
                                            const SymmetryPublicationProbe *publish = nullptr);

/* Legacy page escrow: owns detached allocations, never descriptor addresses.
 * The native caller must keep this alive through retirement of its old
 * Sculpt view. This is not a reader lease or global depsgraph barrier. */
class LegacySymmetryRetiredPages {
  std::vector<float (*)[3]> pages_;

 public:
  LegacySymmetryRetiredPages() = default;
  LegacySymmetryRetiredPages(const LegacySymmetryRetiredPages &) = delete;
  LegacySymmetryRetiredPages &operator=(const LegacySymmetryRetiredPages &) = delete;
  ~LegacySymmetryRetiredPages();
  bool reserve(size_t count);
  /* Requires pre-reserved space for every exchanged page. */
  void adopt(float (*&page)[3]) noexcept;
};

bool symmetry_legacy_detail_available(const Mesh &mesh, const MultiresModifierData &mmd);

bool symmetrize_active_detail(Object &object, const float3 &origin, const float3 &normal, float source_sign, float tolerance, bool respect_mask, std::string &error, LegacySymmetryRetiredPages &retired);
bool symmetrize_multires_base(Object &object, const float3 &origin, const float3 &normal, float source_sign, float tolerance, bool respect_mask, std::string &error, LegacySymmetryRetiredPages &retired);

/* Zero is reserved for new BMesh elements. V2 avoids interpreting legacy zero-based IDs as
 * the first surviving corner. Seed these attributes before converting the mesh to BMesh. */
inline constexpr char corner_id_attribute[] = ".sculpt_layer_corner_id_v2";
inline constexpr char corner_prev_attribute[] = ".sculpt_layer_corner_prev_v2";
inline constexpr char corner_next_attribute[] = ".sculpt_layer_corner_next_v2";
inline constexpr char corner_face_size_attribute[] = ".sculpt_layer_face_size_v2";
inline constexpr char vertex_id_attribute[] = ".sculpt_layer_vertex_id";

/** Runtime sparse-grid support index. Opt-in cache; output is an owned copy.
 * Invalidation accompanies payload allocation, free and existing layer edits. */
bool payload_grids(const MultiresSculptLayer &layer, int expected_grids, Vector<int> &r_grids);
void payload_index_invalidate(const MultiresSculptLayer *layer = nullptr);

/** Progressively migrate legacy dense storage to sparse storage.
 * Returns the number of payload bytes released when the requested grid is
 * finite and exactly zero. Each unchanged grid is scanned at most once until
 * that layer is edited or its descriptor storage changes. */
int64_t compact_legacy_zero_grid(MultiresSculptLayer &layer, int grid);
/** Convert fully zero legacy payloads to implicit sparse grids.
 * Intended for file-load, explicit maintenance, or other non-interactive boundaries. */
int64_t compact_legacy_zero_payloads(MultiresModifierData &mmd,
                                     int *r_compacted_grids = nullptr);

/** True when a layer contributes to evaluation at all: visible, finite and non-zero strength.
 * This is useful for performance-sensitive callers which want to pre-filter layers before
 * iterating over every grid/sample. */
bool is_effective(const MultiresSculptLayer &layer);

/** L0 storage primitives. No original mesh positions are modified by these calls.
 * The sculpt/evaluation/undo integration is a separate gate. */
bool base_has_visible_layers(const MultiresModifierData &mmd);
MultiresModifierData *base_modifier(Object &object);
MultiresSculptLayer *base_recording_layer(Object &object);
void base_ensure_vertex_ids(Mesh &mesh);
bool base_remap_after_topology_edit(MultiresModifierData &mmd, Mesh &mesh);
/** Stage cage remapping and vertex identity; publish only when the synchronous
 * corner-binding preparation succeeds. Callback must not evaluate the depsgraph,
 * change point topology or modify the layer list. */
bool base_remap_for_l0_subdivision(MultiresModifierData &mmd,
                                  Mesh &mesh,
                                  FunctionRef<bool()> prepare_binding);
void initialize_layer_grids(MultiresModifierData &mmd, int level, int corners_num);
bool base_deltas_ensure(MultiresSculptLayer &layer, int verts_num);
bool base_deltas_apply(const MultiresModifierData &mmd, MutableSpan<float3> positions);
bool base_deltas_record(MultiresSculptLayer &layer,
                        Span<int> vertices,
                        Span<float3> translations);
/** Explicit surviving-vertex map; -1 creates zero delta. All layers publish together. */
bool base_deltas_remap(MultiresModifierData &mmd, int old_verts_num, Span<int> new_to_old);

/** Commit pending CCG changes to the OLD active layer before changing the stack.
 * False means the caller must leave the stack and PBVH untouched.
 * Optional output certifies local top-level publication with an unchanged
 * live CCG surface; false is the conservative default for every other path. */
bool commit(Object &object, bool *r_local_surface_preserved = nullptr);

/** Fast path for a relative Shape Key value change while Sculpt Multires is live.
 * Returns false when the caller must fall back to normal dependency-graph evaluation. */
bool shape_key_fast_update(Object &object, Key &key, KeyBlock &key_block);

/** Validate every grid before modifying any displacement storage. */
bool compatible(const MultiresModifierData &mmd, const Mesh &mesh);
/** Exact identity-flush admission for a corrected internal HR master.
 * Read-only; verifies the existing binding, native base, UID directory and
 * every Axis/Low record against its High sample. Does not certify a changed
 * cage, evaluator lifetime, or topology remap. */
bool corrected_identity_storage_valid(const MultiresModifierData &mmd, const Mesh &mesh);
/** Resample all layer grids to a higher multires level without changing their values. */
bool resample_all(MultiresModifierData &mmd, int new_level, int grids_num);
/** Remap layer grids after a topology edit using an explicit surviving-corner map.
 * Each new corner maps to one old corner or -1 for newly created geometry.
 * Mapped corners must preserve their local grid orientation; callers must not infer
 * identity from the new corner index. Duplicate old indices are rejected.
 * Validate the whole stack before changing anything. New grids contain zero deltas.
 * This operates on layer data only; the caller owns native base MDisps migration.
 * Commit pending sculpt changes before calling and rebuild the evaluated mesh afterwards.
 */
bool remap_surviving_corners(MultiresModifierData &mmd,
                            int old_corners_num,
                            Span<int> new_to_old);
/** Whether any geometric layer, active/inactive Polypaint master or HR Face Set
 * owns companion data that topology operations must preserve. */
bool has_persistent_companions(const MultiresModifierData &mmd);
/** Keep a hidden per-corner identity attribute used to conservatively preserve
 * layer grids across Edit Mode topology changes. */
void ensure_corner_ids(MultiresModifierData &mmd, Mesh &mesh);
/** Bind newly initialized grids in current Mesh order. ONLY call immediately
 * after initializing fresh payload arrays, never to repair an unknown remap. */
bool bind_initialized_corner_grids(MultiresModifierData &mmd, const Mesh &mesh);
/** Prepare L0->HR corner identities before changing geometry. The detached
 * binding owns only sculpt_corner_ids; caller releases it on failure or
 * exchanges it after initializing the new grids. New mesh identity
 * attributes may be created during successful preparation. */
bool prepare_l0_subdivision_corner_binding(const MultiresModifierData &mmd,
                                           Mesh &mesh,
                                           MultiresModifierData &staged);
/** Remap layer grids from the hidden identity attribute after a topology edit.
 * Duplicated or invalid identities are treated as new corners with zero delta.
 * old_corner_ids is captured from the mesh BEFORE replacing it from BMesh and
 * describes the existing modifier grid order. Empty uses the legacy canonical order
 * only for verified legacy canonical IDs; otherwise the serialized modifier
 * binding supplies the old order. Explicit IDs must agree with an existing
 * binding. Non-canonical legacy files migrate via captured pre-Edit IDs.
 * Binding is copied/freed/serialized with the modifier, not the Mesh. */
bool remap_after_topology_edit(MultiresModifierData &mmd,
                               Mesh &mesh,
                               BitVector<> *r_reset_corners = nullptr,
                               Span<int> old_corner_ids = {},
                               bool exact_detached_subset = false,
                               multires_layer_residual::SeparateAllocationLedger *separate_ledger = nullptr,
                               const multires_layer_residual::SeparateOwnedPages *protected_pages = nullptr);
/** Recording requires a visible layer with finite non-zero strength at a valid sculpt level, including L0. */
bool can_record(const MultiresModifierData &mmd, const Mesh &mesh);
/** Bake contributions into the native CD_MDISPS base. Reject hidden variants,
 * shared mesh data and non-finite results. Caller must commit first. */
bool bake_visible_to_base(MultiresModifierData &mmd, Mesh &mesh);
/** Explicit visible-only bake, same native cage and grid frame. Caller commits
 * pending Sculpt before entering Object Mode, establishes a pre-bake Memfile
 * checkpoint and tags mesh/object after publication. Hidden layers are retained.
 * Non-zero visible L0 deltas require frame rebasing and are rejected.
 * validate_only performs all finite/layout checks without writable access.
 * remove_layers=false retains empty layers with unchanged Strength/visibility.
 * Returns nullptr on success or an error before publishing any numeric data. */
const char *merge_visible_to_base(MultiresModifierData &mmd,
                                  Mesh &mesh,
                                  bool remove_layers = true,
                                  bool validate_only = false);

/** Bake procedural Multires texture displacement into the active Sculpt Layer.
 * When respect_mask is true, only unmasked influence is baked and live displacement is left enabled
 * by the operator so masked regions keep their appearance. */
bool bake_texture_displacement_to_active(Depsgraph *depsgraph,
                                         Object &object,
                                         bool respect_mask,
                                         bool &r_used_mask);
/** Sample the native grid mask onto a detached subdivided mesh.
 * True with an empty result means no grid mask exists; false is a sampling failure. */
bool shrinkwrap_mesh_masks(subdiv::Subdiv &subdiv,
                           const subdiv::ToMeshSettings &settings,
                           const Mesh &base_mesh,
                           int verts_num,
                           Array<float> &r_masks);
bool shrinkwrap_mesh(Depsgraph *depsgraph,
                     Object &object,
                     const MultiresModifierData &mmd,
                     Mesh &mesh,
                     bool respect_mask = true,
                     Span<float> sampled_masks = {});
bool shrinkwrap_ccg(Depsgraph *depsgraph,
                    Object &object,
                    const MultiresModifierData &mmd,
                    const Mesh &base_mesh,
                    SubdivCCG &ccg,
                    bool respect_mask = true);
bool bake_shrinkwrap_to_active(Depsgraph *depsgraph,
                              Object &object,
                              bool respect_mask,
                              bool &r_used_mask);

/** DETAIL_TRANSFER_V01: import point translations scattered using native
 * Multires vertex order into a staged new layer. Caller validates the frozen
 * preview topology/positions and establishes Object Mode Memfile Undo first.
 * Existing base/mask/color/Face Set/layer numeric payloads are never written. */
const char *detail_delta_import_to_new_layer(Object &object,
                                            const Mesh &delta_mesh,
                                            const char *name);

MultiresSculptLayer *add(MultiresModifierData &mmd, const char *name, int level, int grids_num);
void remove(MultiresModifierData &mmd, MultiresSculptLayer &layer);
MultiresSculptLayer *active(MultiresModifierData &mmd);
const MultiresSculptLayer *active(const MultiresModifierData &mmd);
void set_active(MultiresModifierData &mmd, int index);
/** Reorder a layer while keeping the same logical layer active.
 * Callers must commit pending sculpt changes before changing stack order. */
bool move(MultiresModifierData &mmd, int from_index, int to_index);
/* Lightweight organizational Sculpt Layer groups. */
bool group_with_below(MultiresModifierData &mmd);
bool group_create_from_active(MultiresModifierData &mmd);
bool group_add_active(MultiresModifierData &mmd, int group_id);
bool group_rename(MultiresModifierData &mmd, int group_id, const char *name);
bool group_move(MultiresModifierData &mmd, int group_id, int direction);
bool group_dissolve(MultiresModifierData &mmd, int group_id);
bool group_delete(MultiresModifierData &mmd, int group_id);
bool group_merge(MultiresModifierData &mmd, int group_id);
bool group_remove_active(MultiresModifierData &mmd);
bool group_toggle_visibility(MultiresModifierData &mmd, int group_id);
bool group_toggle_collapsed(MultiresModifierData &mmd, int group_id);

MultiresSculptLayer *duplicate(MultiresModifierData &mmd, const MultiresSculptLayer &source);
/** Detached deep copy used by focused editor Undo snapshots. */
MultiresSculptLayer *clone_detached(const MultiresSculptLayer &source);
/** Detached immutable High reader; only an already managed, uncorrected source is admitted.
 * Caller must hold the existing descriptor mutation/retirement exclusion during cloning.
 * The result owns its descriptors and retains High pages independently; free via destroy_detached. */
MultiresSculptLayer *clone_detached_high_reader(const MultiresSculptLayer &source);
/** Raw structural and Undo writers must refuse managed layer stacks. */
bool legacy_high_stack_write_allowed(const MultiresModifierData &mmd);
/** Authority check only; does not establish evaluator quiescence. */
bool high_stack_transfer_allowed(const MultiresModifierData &mmd);
/** Diagnostic only: caller must guarantee structural exclusion and evaluator quiescence. */
bool probe_high_separate_partition(MultiresModifierData &mmd,
                                   const std::vector<size_t> &first,
                                   const std::vector<size_t> &second,
                                   size_t fail_before_layer = 0);
/** Stage the exact Axis/Low DNA rows of a validated REC proposal into two
 * empty, detached metadata-only layers with matching UID and level.
 * No numeric response or native frame validation is implied: the caller
 * must retain the rebase dependencies from plan. Not a publishing API.
 * On refusal neither destination nor source is changed. */
bool prepare_separate_rec_proposal(
    const MultiresSculptLayer &source,
    const multires_layer_residual::SeparateCorrectionPlan &plan,
    MultiresSculptLayer &first,
    MultiresSculptLayer &second);

/** Bounded terminal Separate bridge. Caller retains the original modifier
 * and both validated/rebased destination owners until this journal resolves.
 * No writable authority while pending. The caller must guarantee serialized
 * Main/MemFile access, a clean Edit flush and retired mutable aliases.
 * No post-commit allocation; destruction without publish restores the exact
 * original child page addresses. */
class SeparateHighReuse {
 public:
  virtual ~SeparateHighReuse() = default;
  virtual size_t reused_bytes() const noexcept = 0;
  virtual void rollback() noexcept = 0;
  virtual void publish() noexcept = 0;
};

std::unique_ptr<SeparateHighReuse> begin_separate_high_reuse(
    const Mesh &source_mesh,
    MultiresModifierData &source,
    const Mesh &first_mesh,
    MultiresModifierData &first,
    const Mesh &second_mesh,
    MultiresModifierData &second);

/** REC-aware diagnostic; no publication. Same exclusion contract as HIGH probe. */
bool probe_high_separate_partition_with_rec(MultiresModifierData &mmd,
                                            const Mesh &mesh,
                                            const std::vector<size_t> &first,
                                            const std::vector<size_t> &second,
                                            size_t fail_before_layer = 0);
/* Diagnostic admission: caller guarantees exclusive allocations and quiescence. */
bool adopt_high_stack_for_native(MultiresModifierData &mmd, size_t &r_masters);


/** Transactional structural handoff. Caller must retire borrowed CCG/evaluator
 * aliases, invalidate dependent caches and serialize the subsequent mutation.
 * On refusal the stack and copied-byte output remain unchanged. */
bool materialize_high_stack_for_legacy(MultiresModifierData &mmd,
                                       size_t copy_budget,
                                       size_t &r_copied_bytes);
/* Q07E3b: dormant bounded storage, no evaluator consumption/publication.
 * Set accepts an EMPTY detached owner only. Structural validation does not
 * certify the corner binding or actual high payload; caller must do that. */
constexpr int residual_stage_limit = 128;
bool residual_stage_present(const MultiresSculptLayer &layer);
bool residual_stage_valid(const MultiresSculptLayer &layer);
/* Axis and Low have independent descriptors; mutation guards must check both. */
bool axis_stage_present(const MultiresSculptLayer &layer);
bool axis_stage_valid(const MultiresSculptLayer &layer);
bool correction_stage_present(const MultiresSculptLayer &layer);
/** Descriptor-only check, including invalid nonempty staging. */
bool correction_stage_present(const MultiresModifierData &mmd);
bool axis_stage_set_detached(MultiresSculptLayer &layer,
                            Span<MultiresLayerAxisStage> records);
bool residual_stage_set_detached(MultiresSculptLayer &layer,
                                Span<MultiresLayerResidualStage> records);
/** Free a detached layer created by #clone_detached or removed with #detach. */
void destroy_detached(MultiresSculptLayer &layer);
/** Transfer a live layer out of the modifier without freeing its payload. */
void detach(MultiresModifierData &mmd, MultiresSculptLayer &layer);
MultiresSculptLayer *previous(MultiresModifierData &mmd, const MultiresSculptLayer &layer);
bool merge_down(MultiresModifierData &mmd);
/** Merge visible layer contributions into the first layer; reject invalid input
 * without deleting or modifying source payloads. Keeps zero grids sparse. */
bool flatten(MultiresModifierData &mmd);
void set_solo(MultiresModifierData &mmd, int index);
void set_visible(MultiresSculptLayer &layer, bool visible);
void clear(MultiresModifierData &mmd);
void copy(MultiresModifierData &dst, const MultiresModifierData &src);
/** Generic copy callback must retire destination readers, clear owned data and shallow-copy DNA. */
void copy_after_generic(MultiresModifierData &dst, const MultiresModifierData &src,
                        bool reuse_high, FunctionRef<void()> generic_copy,
                        bool share_managed_high = false);
/** RC2 private reader construction only. Copy native metadata and companions
 * but leave High page slots null. The caller must install an independent
 * immutable reader lease in every materialized slot before binding.
 * Never publish or use this incomplete descriptor as a master. */
void copy_rc2_private_without_high(MultiresModifierData &dst,
                                  const MultiresModifierData &src,
                                  bool omit_color_faceset = false);

void polypaint_clear(MultiresModifierData &mmd);
/** Non-owning read view for one named attribute; never clear/free the view. */
bool polypaint_attribute_view(const MultiresModifierData &mmd,
                             const char *name, MultiresModifierData &r_view);
/** Main-thread ownership exchange, before brush Undo capture. No payload copy. */
bool polypaint_attribute_activate(MultiresModifierData &mmd, const char *name);
void polypaint_attribute_remove(MultiresModifierData &mmd, const char *name);
bool polypaint_attribute_rename(MultiresModifierData &mmd, const char *old_name,
                               const char *new_name);
void polypaint_attributes_clear(MultiresModifierData &mmd);
/** Opt-in independent Paint resolution. No geometry/layer publication. */
bool polypaint_lazy_master_enabled();
/** Stage a larger (or first) color master without modifying the source.
 * Only color-master fields in the empty destination are populated; caller owns
 * them through polypaint_clear. Existing samples are copied exactly, sparse
 * corners remain implicit. Never downsample or change base-corner topology. */
bool polypaint_stage_master(const MultiresModifierData &source,
                           int level,
                           int corners_num,
                           MultiresModifierData &destination);
/** Swap color-master ownership only; does not touch Sculpt Layers or geometry. */
void polypaint_swap_master(MultiresModifierData &a, MultiresModifierData &b);
float (*polypaint_grid_ensure(MultiresModifierData &mmd, int corner))[4];
const float (*polypaint_grid(const MultiresModifierData &mmd, int corner))[4];
bool polypaint_grid_discard(MultiresModifierData &mmd, int corner);
bool polypaint_resample(MultiresModifierData &mmd, int new_level);
bool polypaint_ensure(MultiresModifierData &mmd, int level, int grids_num);
/** Writer for the *current* sculpt resolution only. Never write master colors
 * through a lower-resolution CCG index. */
/* polypaint_grid_ensure(...) above is intentionally sculpt-level guarded. */
/** Explicit master-resolution writer for operations that know the stored stride
 * (for example, sculpt Undo). Does not change the color master resolution. */
float (*polypaint_grid_ensure_master(MultiresModifierData &mmd, int corner))[4];
/** Bilinear read-only sampling of high-resolution color at any sculpt level.
 * Grid u,v in [0,1]; false means absent/invalid and writes opaque white. */
bool polypaint_sample_grid(const MultiresColorGrid &grid, float u, float v, float r_rgba[4]);
bool polypaint_sample(const MultiresModifierData &mmd,
                      int corner,
                      float u,
                      float v,
                      float r_rgba[4]);


/** CPU-first Polypaint V0.2a: read existing painted master or interpolate the
 * named mesh Color Attribute (including BYTE_COLOR / POINT via attribute adaptation).
 * Returns false if neither valid painted data nor an attribute exists. */
bool polypaint_sample_with_base(const MultiresModifierData &mmd,
                                const Mesh &base_mesh,
                                const char *attribute_name,
                                int corner,
                                float u,
                                float v,
                                float r_rgba[4]);
/** Initialize a complete dense master grid from the base color attribute.
 * The base corner patch is resolved once and rows are sampled in parallel. */
bool polypaint_fill_grid_from_base(const Mesh &base_mesh,
                                   const char *attribute_name,
                                   int corner,
                                   int level,
                                   float (*r_colors)[4]);
/** Materialize a CCG grid only when painting first touches it. Initializes the
 * grid from the mesh attribute; never creates a silently-white source. */
float (*polypaint_grid_ensure_from_base(MultiresModifierData &mmd,
                                        const Mesh &base_mesh,
                                        const char *attribute_name,
                                        int corner))[4];
/** Paint a color sample at the requested sculpt level while keeping the
 * high-resolution master untouched except for an interpolated color difference.
 * Caller owns Undo transaction, redraw notification and neighboring seam copies. */
bool polypaint_write_coarse_sample(MultiresModifierData &mmd,
                                   const Mesh &base_mesh,
                                   const char *attribute_name,
                                   int corner,
                                   int paint_level,
                                   int x,
                                   int y,
                                   const float rgba[4]);

/** Persistent high-resolution Face Sets on Multires CCG grids.
 * Uniform grids stay allocation-free. Dense IDs are created lazily only for
 * grids containing a boundary. The stored level is a master level: sampling a
 * lower sculpt level never destroys high-resolution data. */
void faceset_clear(MultiresModifierData &mmd);
bool faceset_ensure_from_mesh(MultiresModifierData &mmd, const Mesh &mesh, int level);
bool faceset_resample_up(MultiresModifierData &mmd, int new_level);
/** Apply an already validated promotion. Caller guarantees unchanged valid
 * directory and exclusive synchronous mutation since faceset_master_valid;
 * target in [1,13]. No recoverable failure after geometry publication. */
void faceset_resample_up_prevalidated(MultiresModifierData &mmd, int new_level);
int *faceset_grid_ensure_dense(MultiresModifierData &mmd, int corner);
const int *faceset_grid(const MultiresModifierData &mmd, int corner);
int faceset_sample(const MultiresModifierData &mmd,
                   int corner,
                   float grid_u,
                   float grid_v,
                   int fallback_id);

/* MULTIRES_FACESETS_DRAW_V01: categorical master editing, with serial preflight
 * before paint/Undo workers. Changes only Face Set IDs, never geometry. */
bool faceset_high_resolution_enabled();
bool faceset_master_valid(const MultiresModifierData &mmd, int grids_num);
int faceset_next_available_id(const MultiresModifierData &mmd, int base_next_id);
bool faceset_paint_grid(MultiresModifierData &mmd,
                       int corner,
                       int paint_side,
                       Span<float> factors,
                       float threshold,
                       int id);
bool faceset_grid_swap(MultiresModifierData &mmd, int corner, MutableSpan<int> undo_values);

/** Add the layer displacement to a tangent-space displacement vector.
 * Returns false when the layer cannot be evaluated at the requested level.
 */
/* V4.5a sparse Sculpt Layer foundation.
 * A null per-grid displacement payload represents an implicit all-zero grid.
 * grid_ensure() materializes only the requested grid. */
float (*grid_ensure(MultiresSculptLayer &layer, int corner))[3];

/**
 * Materialize a grid while a caller-owned batch transaction is in progress.
 * The caller must call weight_hot_delta_cache_invalidate(&layer) exactly once
 * after the batch, including failure paths. This avoids serializing thousands
 * of independent allocations on the global cache mutex.
 */
float (*grid_ensure_deferred_cache_invalidation(MultiresSculptLayer &layer, int corner))[3];
bool sample_tangent(const MultiresSculptLayer &layer,
                    int corner,
                    int grid_size,
                    float grid_u,
                    float grid_v,
                    float r_tangent_D[3]);


/* LAYER_VISIBLE_DIRECT_DELTA_V2_1_BKE */
/* LAYER_WEIGHT_HOT_CACHE_INVALIDATION_V1
 * Drop cached object-space layer deltas after persistent payload mutation.
 * nullptr invalidates the current hot layer unconditionally. */
/* Revoke experimental absolute references without evicting unit deltas. */
namespace absolute_v01 {
struct Reference;
}
/* Diagnostic snapshot only. Caller serializes native CCG access. */
struct WeightObservation {
  uint64_t view_generation = 0;
  uint64_t surface_epoch = 0;
  uint64_t composition_epoch = 0;
  uint64_t composition_revision = 0;
  uint64_t payload_revision = 0;
  uint64_t layer_uid = 0;
  int level = 0;
};
WeightObservation weight_absolute_observe(SubdivCCG &ccg, const MultiresSculptLayer &layer);
/* Detached diagnostic capture only; caller serializes CCG access. */
bool weight_absolute_shadow_capture(SubdivCCG &ccg,
                                    const MultiresSculptLayer &layer,
                                    Span<int> footprint,
                                    float previous_weight,
                                    int64_t budget,
                                    absolute_v01::Reference &destination);

/* Pre-write, read-only tangent oracle; no cache population or live writes. */
bool weight_absolute_shadow_compose(Object &object,
                                    MultiresModifierData &mmd,
                                    const MultiresSculptLayer &layer,
                                    const absolute_v01::Reference &reference,
                                    Span<int> payload_grids,
                                    float next_weight,
                                    int64_t budget,
                                    Array<float3> &destination);

/* D7-C06A: diagnostic admission only; no coordinate publication.
 * Caller must serialize the native CCG and supply validated grid coverage. */
bool weight_stable_capture_initial(Object &object,
                                   MultiresModifierData &mmd,
                                   const MultiresSculptLayer &layer,
                                   Span<int> footprint,
                                   Span<int> payload,
                                   float previous_weight,
                                   bool native_admitted,
                                   int64_t budget);

/* Detached diagnostic transaction adapters. No publication authority.
 * The caller must independently establish every completion proof. */
enum class StableWeightChange { Strength, Visibility };
bool weight_stable_prepare(SubdivCCG &ccg, const MultiresSculptLayer &layer,
                           float previous_weight, float next_weight,
                           StableWeightChange change, bool native_admitted,
                           int64_t budget, int64_t external_charge,
                           Array<float3> &destination);
bool weight_stable_complete(SubdivCCG &ccg, const MultiresSculptLayer &layer,
                            float weight, StableWeightChange change,
                            bool exclusive_scalar_verified, bool native_completed,
                            bool lifetime_verified, bool footprint_verified);
bool weight_stable_verify_coverage(SubdivCCG &ccg, Span<int> footprint, Span<int> payload);
bool weight_stable_complete_shadow(SubdivCCG &ccg, const MultiresSculptLayer &layer,
                                   float weight, StableWeightChange change,
                                   bool observations_matched);
void weight_stable_revoke(SubdivCCG &ccg);

void weight_absolute_composition_invalidate();
void weight_hot_delta_cache_invalidate(const MultiresSculptLayer *layer = nullptr);

/** Retire only rebuildable numeric caches associated with this mesh after a
 * successful Sculpt exit. No payload mutation, revision change or CCG release. */
void release_idle_sculpt_caches(const Mesh &mesh);

bool weight_direct_delta(Object &object,
                         MultiresModifierData &mmd,
                         const MultiresSculptLayer &layer,
                         float weight_delta,
                         blender::BitVector<> *r_affected_faces,
                         bool *r_hot_cache_hit = nullptr,
                         const blender::Span<int> *validated_payload_grids = nullptr,
                         bool require_readonly_context = false);

bool visible_direct_delta(Object &object,
                          MultiresModifierData &mmd,
                          const MultiresSculptLayer &layer,
                          bool make_visible,
                          blender::BitVector<> &r_affected_faces);

}  // namespace bke::multires_layers
}  // namespace blender
