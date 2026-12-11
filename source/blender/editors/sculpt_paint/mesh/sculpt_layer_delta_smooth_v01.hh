/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BLI_listbase.h"
#include "MEM_guardedalloc.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "BKE_mesh.hh"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_layer_smooth_reference.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_report.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_subdiv_ccg.hh"
#include "BLI_map.hh"
#include "BLI_bit_vector.hh"
#include "BLI_bit_span_ops.hh"
#include "BLI_set.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BLI_math_matrix.hh"
#include "DNA_brush_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"
#include "sculpt_intern.hh"
#include "RNA_access.hh"
#ifdef WITH_STABLE01_SMOOTH_WARP
#  include "smooth_ccg_alias.hh"
#  include "smooth_regional_graph.hh"
#endif

namespace blender::ed::sculpt_paint::layer_delta_smooth_v01 {
inline bool enabled()
{
  const char *v = std::getenv("BLENDER_SCULPT_LAYER_DELTA_SMOOTH");
  return v && v[0] == '1' && v[1] == '\0';
}
/* Full grids in the actual brush region use contiguous values and validity bits.
 * Neighbor-only halo samples remain sparse: touching one seam must not allocate
 * a complete high-resolution neighboring grid. Writes finish before worker reads. */
class SampleStore {
  int area_ = 0;
  bool compact_ = false;
  Map<int, int64_t> grids_;
  Vector<float3> values_;
  BitVector<> valid_;
  Map<int, float3> sparse_;
 public:
  void configure(const int area)
  {
    BLI_assert(area_ == 0 || area_ == area);
    if (area_ != 0) { return; }
    area_ = area;
    const char *env = std::getenv("BLENDER_SCULPT_DELTA_COMPACT_BUFFERS");
    /* Tiny L1/L2 grids do not justify a second grid lookup. */
    compact_ = area >= 25 && (!env || env[0] != '0');
  }
  void prepare_grid(const int grid)
  {
    if (!compact_ || grids_.contains(grid)) { return; }
    const int64_t offset = values_.size();
    grids_.add(grid, offset);
    values_.resize(offset + area_);
    valid_.resize(offset + area_, false);
  }
  const float3 *lookup_ptr(const int index) const
  {
    if (compact_) {
      if (const int64_t *offset = grids_.lookup_ptr(index / area_)) {
        const int64_t i = *offset + index % area_;
        if (valid_[i]) { return &values_[i]; }
      }
    }
    return sparse_.lookup_ptr(index);
  }
  /* Serial capture only: move a previously captured halo sample into its
   * prepared dense grid. No recomputation and no mutable worker lookup. */
  const float3 *lookup_or_promote(const int index)
  {
    if (compact_) {
      if (const int64_t *offset = grids_.lookup_ptr(index / area_)) {
        const int64_t i = *offset + index % area_;
        if (valid_[i]) { return &values_[i]; }
        if (const float3 *value = sparse_.lookup_ptr(index)) {
          values_[i] = *value;
          valid_[i].set();
          sparse_.remove_contained(index);
          return &values_[i];
        }
        return nullptr;
      }
    }
    return sparse_.lookup_ptr(index);
  }
  /* A prepared directory alone is not proof of initialized samples. */
  /* A formerly halo-only grid can retain sparse entries after promotion.
   * Only expose a direct span when every dense sample is actually initialized. */
  const float3 *complete_grid_data(const int grid) const
  {
    if (compact_) {
      if (const int64_t *offset = grids_.lookup_ptr(grid)) {
        const BoundedBitSpan valid = valid_;
        if (!bits::any_bit_unset(valid.slice(IndexRange(*offset, area_)))) {
          return values_.data() + *offset;
        }
      }
    }
    return nullptr;
  }
  const float3 *prepared_grid_data(const int grid) const
  {
    return complete_grid_data(grid);
  }
  bool contains(const int index) const { return lookup_ptr(index) != nullptr; }
  const float3 &lookup(const int index) const
  {
    const float3 *value = lookup_ptr(index);
    BLI_assert(value != nullptr);
    return *value;
  }
  void add(const int index, const float3 &value)
  {
    if (compact_) {
      if (const int64_t *offset = grids_.lookup_ptr(index / area_)) {
        const int64_t i = *offset + index % area_;
        BLI_assert(!valid_[i]);
        values_[i] = value;
        valid_[i].set();
        return;
      }
    }
    sparse_.add(index, value);
  }
};
struct State {
  Object *object = nullptr;
  /* Freeze the routing decision before Shift switches to the Smooth asset. */
  Object *native_object = nullptr;
  Array<float3> mesh_reference;
  bool mesh_l0 = false;
  bool persistent_coarse_reference = false;
  SubdivCCG *ccg = nullptr;
  const MultiresSculptLayer *layer = nullptr;
  const MDisps *grid_directory = nullptr;
  const void *base_directory = nullptr;
  int last_validated_grid = -1;
  Set<int> validated_grids;
  float layer_strength = 0.0f;
  Span<int> ptex;
  /* Borrowed from this live CCG's single coarse reference; no per-stroke topology. */
  const bke::multires_layers::SmoothL0Reference *base_delta_reference = nullptr;
  /* DELTA_SMOOTH_COARSE_V02: persistent layer grids remain at maximum resolution. */
  int stored_grid_size = 0;
  int sample_stride = 0;
  SampleStore raw_offsets;
  SampleStore reference;
  Set<int> prepared_grids;
  bool reuse_prepared = true;
  bool ready = false;
#ifdef WITH_STABLE01_SMOOTH_WARP
  bool gpu_halo_disabled = false; // sticky for this protected reference
#endif
};
inline State &state() { static State value; return value; }
inline void reset() { state() = State{}; }

inline bool valid_base_directory(const MultiresSculptLayer &layer, const Mesh &mesh)
{
  return !layer.base_deltas ||
         (layer.base_verts_num == mesh.verts_num &&
          MEM_allocN_len(layer.base_deltas) >= size_t(mesh.verts_num) * sizeof(float[3]));
}
inline bool bind_grid_directory(State &s, const MultiresSculptLayer &layer, const SubdivCCG &ccg)
{
  if (!layer.disps || layer.grids_num <= 0 || layer.grids_num != ccg.grids_num ||
      MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps)) {
    return false;
  }
  s.grid_directory = layer.disps;
  s.base_directory = layer.base_deltas;
  return true;
}
/* Serial, stroke-local validation of actual payload extents. Common interior
 * samples reuse the last grid; shared border aliases are validated once too. */
inline bool validate_grid(State &s, const int grid_index)
{
  if (!s.layer || s.layer->disps != s.grid_directory || !s.grid_directory ||
      grid_index < 0 || grid_index >= s.layer->grids_num) {
    return false;
  }
  if (s.last_validated_grid == grid_index) { return true; }
  if (!s.validated_grids.contains(grid_index)) {
    const MDisps &grid = s.grid_directory[grid_index];
    if (grid.level != s.layer->level ||
        grid.totdisp != s.stored_grid_size * s.stored_grid_size ||
        (grid.disps && MEM_allocN_len(grid.disps) < size_t(grid.totdisp) * sizeof(float[3]))) {
      return false;
    }
    s.validated_grids.add(grid_index);
  }
  s.last_validated_grid = grid_index;
  return true;
}

/* Keep the protected surface captured by the previous stroke while its active-layer
 * coordinates are still pending in the live CCG.  Rebuilding that same reference
 * used to require a full Multires Commit at the start of every Smooth stroke.
 * Pointer/shape/strength checks deliberately make this a very narrow reuse path:
 * any layer-stack, level or evaluated-surface change falls back to normal setup. */
inline bool can_reuse_pending_reference(const State &s,
                                        Object &object,
                                        const SculptSession &ss,
                                        const MultiresModifierData &mmd,
                                        const MultiresSculptLayer *layer)
{
  const SubdivCCG *ccg = ss.subdiv_ccg;
  return s.ready && !s.mesh_l0 && !s.persistent_coarse_reference &&
         s.object == &object && s.ccg == ccg && s.layer == layer &&
         ccg && ccg->grid_size > 1 && ccg->dirty.coords && layer && layer->disps &&
         layer->disps == s.grid_directory && layer->base_deltas == s.base_directory &&
         layer->strength == s.layer_strength &&
         ccg->level == mmd.sculptlvl && layer->level == mmd.totlvl &&
         layer->grids_num == ccg->grids_num &&
         s.stored_grid_size == bke::subdiv::grid_size_from_level(layer->level) &&
         s.sample_stride == (s.stored_grid_size - 1) / (ccg->grid_size - 1);
}
inline bool isolation_requested(const Object &object,
                                const Brush &brush,
                                const bool force_smooth)
{
  /* Shift Smooth is prepared before Blender switches from the current brush to
   * the Smooth asset. Read one explicit Smooth policy so the originating
   * brush's direction and per-brush Preserve setting cannot change routing. */
  if (force_smooth || brush.sculpt_brush_type == SCULPT_BRUSH_TYPE_SMOOTH) {
    PointerRNA object_ptr = RNA_id_pointer_create(const_cast<ID *>(&object.id));
    PropertyRNA *smooth_prop = RNA_struct_find_property(
        &object_ptr, "sculpt_smooth_preserve_other_layers");
    if (smooth_prop != nullptr) {
      return RNA_property_boolean_get(&object_ptr, smooth_prop);
    }
  }
  PointerRNA ptr = RNA_id_pointer_create(const_cast<ID *>(&brush.id));
  PropertyRNA *prop = RNA_struct_find_property(&ptr, "sculpt_preserve_other_layers");
  /* Preserve the established Delta Smooth policy if startup RNA is unavailable. */
  return prop == nullptr || RNA_property_boolean_get(&ptr, prop);
}
inline bool uses_native_smooth(const Object &object)
{
  return state().native_object == &object;
}
inline bool targets_layer(const MultiresModifierData &mmd)
{
  return !(mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
         bke::multires_layers::base_has_visible_layers(mmd);
}
inline bool finite(const float3 &v)
{
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool fail(const char *reason)
{
  state().ready = false;
  std::fprintf(stderr, "[LAYER_DELTA_SMOOTH_V01] stopped=%s\n", reason);
  return false;
}
/* L0 is propagated into one numeric reference owned by the live CCG. Exact
 * input comparison makes unchanged strokes cheap and detects L0/weight edits. */
inline bool prepare_base_delta(State &s, Object &object)
{
  if (!s.layer->base_deltas) { return true; }
  const auto *mmd = object.runtime->sculpt_session->multires_modifier;
  const Mesh *mesh = BKE_mesh_from_object(&object);
  if (!mmd || mmd->modifier.prev != nullptr || !mesh) { return false; }
  return bke::multires_layers::smooth_l0_reference_prepare(
      *s.layer, *mesh, *s.ccg, s.base_delta_reference);
}
/* Must run before stroke_cache_init and stroke Undo begin. Previous pending coordinates
 * are committed in their existing frame, never by temporarily hiding/reweighting layers. */
/* Coarse layer isolation uses vertex deltas directly, never a temporary subdivision. */
inline bool mesh_protected_offsets(Object &object, const MultiresModifierData &mmd,
                                   Array<float3> &offsets, ReportList *reports)
{
  const Mesh &mesh = *id_cast<Mesh *>(object.data);
  const auto *active = bke::multires_layers::active(mmd);
  if (!active || !bke::multires_layers::can_record(mmd, mesh) ||
      mmd.modifier.prev || mmd.modifier.next || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled) {
    BKE_report(reports, RPT_ERROR, "L0 layer isolation requires a valid active layer and Multires as the only modifier");
    return false;
  }
  if (!valid_base_directory(*active, mesh)) { return false; }
  offsets.reinitialize(mesh.verts_num); offsets.fill(float3(0));
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (&layer == active || !bke::multires_layers::is_effective(layer) || !layer.base_deltas) { continue; }
    if (!valid_base_directory(layer, mesh)) { return false; }
    for (const int i : offsets.index_range()) {
      offsets[i] += float3(layer.base_deltas[i]) * layer.strength;
      if (!finite(offsets[i])) { return false; }
    }
  }
  return true;
}
inline bool begin(Object &object, const Brush &brush, ReportList *reports, const bool force_smooth = false)
{
  if (!enabled() || (!force_smooth && brush.sculpt_brush_type != SCULPT_BRUSH_TYPE_SMOOTH &&
                     brush.autosmooth_factor <= 0.0f)) {
    reset();
    return true;
  }
  /* Disabling isolation must bypass both its preflight and its brush dispatcher.
   * L0 layer data remains untouched and is handled by ordinary Multires Commit. */
  if (!isolation_requested(object, brush, force_smooth)) {
    reset();
    state().native_object = &object;
    return true;
  }
  SculptSession *ss = object.runtime->sculpt_session;
  MultiresModifierData *mmd = ss ? const_cast<MultiresModifierData *>(ss->multires_modifier) : nullptr;
  if (ss && !ss->subdiv_ccg) {
    if (auto *base = bke::multires_layers::base_modifier(object)) {
      if (base->sculptlvl == 0 && targets_layer(*base)) {
        reset();
        State &s = state();
        if (!mesh_protected_offsets(object, *base, s.mesh_reference, reports)) { reset(); return false; }
        const Span<float3> positions = id_cast<Mesh *>(object.data)->vert_positions();
        for (const int i : s.mesh_reference.index_range()) { s.mesh_reference[i] += positions[i]; }
        s.object = &object; s.mesh_l0 = true; s.ready = true;
        return true;
      }
    }
  }
  if (!ss || !ss->subdiv_ccg || !mmd) { reset(); return true; }
  /* Delta Smooth isolates the active layer from the evaluated surface. When
   * Sculpt Base Mesh is the selected target there is no layer to isolate:
   * leave this state empty and let Blender's regular Smooth brush operate on
   * the base mesh, regardless of hidden or zero-strength layers. */
  if (!targets_layer(*mmd)) { reset(); return true; }
  if (mmd->sculpt_layers.is_empty()) { reset(); return true; }
  const MultiresSculptLayer *layer = bke::multires_layers::active(*mmd);
  if (can_reuse_pending_reference(state(), object, *ss, *mmd, layer)) {
    state().validated_grids.clear();
    state().last_validated_grid = -1;
    std::fprintf(stderr,
                 "[LAYER_DELTA_SMOOTH_V01] reuse_pending_reference level=%d strength=%.6f\n",
                 ss->subdiv_ccg->level,
                 layer->strength);
    return true;
  }
  reset();
  const char *error = nullptr;
  if (ss->cache || ss->filter_cache) { error = "Another sculpt operation is active"; }
  else if (!layer ||
           !(layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
           !std::isfinite(layer->strength) || std::abs(layer->strength) < 1e-6f)
  { error = "Delta Smooth requires a visible active layer with nonzero strength"; }
  else if (mmd->totlvl < 1 || mmd->totlvl > 13 || ss->subdiv_ccg->level < 1 ||
           ss->subdiv_ccg->level > mmd->totlvl ||
           ss->subdiv_ccg->level != mmd->sculptlvl || layer->level != mmd->totlvl ||
           layer->grids_num != ss->subdiv_ccg->grids_num ||
           ss->subdiv_ccg->grid_size != bke::subdiv::grid_size_from_level(mmd->sculptlvl) ||
           ss->subdiv_ccg->grid_area != ss->subdiv_ccg->grid_size * ss->subdiv_ccg->grid_size)
  { error = "Delta Smooth requires a valid Multires level and maximum-resolution layer grids"; }
  else if (mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled)
  { error = "Delta Smooth V01 does not support live displacement/shrinkwrap"; }
  if (!error && !force_smooth && brush.sculpt_brush_type == SCULPT_BRUSH_TYPE_SMOOTH &&
      brush.smooth_deform_type != BRUSH_SMOOTH_DEFORM_LAPLACIAN) {
    error = "Delta Smooth V01 supports Laplacian Smooth only";
  }
  if (error) { BKE_report(reports, RPT_ERROR, error); return false; }
  SubdivCCG *ccg = ss->subdiv_ccg;
  const bool pending = ccg->dirty.coords;
  const char *coarse_env = std::getenv("BLENDER_SCULPT_COARSE_SMOOTH_REFERENCE_V01");
  const bool coarse_reference = coarse_env && coarse_env[0] == '1' && coarse_env[1] == '\0' &&
      ccg->level < mmd->totlvl && ccg->subdiv && ccg->subdiv->displacement_evaluator &&
      mmd->modifier.prev == nullptr && mmd->modifier.next == nullptr;
  /* The persistent evaluator does not contain pending CCG edits. Sampling it
   * minus the stored active layer gives the protected reference even across
   * consecutive strokes, without publishing a full-resolution reshape here.
   * Keep dirty flags and the change journal intact for normal commit/Undo. */
  if (!coarse_reference && pending) {
    bke::sculpt_cold_v01::Scope profile("smooth.pending_commit", &object);
    bool preserved = false;
    if (!bke::multires_layers::commit(object, &preserved)) {
      BKE_report(reports, RPT_ERROR, "Cannot commit pending sculpt before Delta Smooth");
      return false;
    }
    if (object.runtime->sculpt_session != ss || ss->subdiv_ccg != ccg) {
      BKE_report(reports, RPT_ERROR, "Delta Smooth surface changed while committing pending sculpt");
      return false;
    }
    profile.mark(preserved ? "commit_retained_ccg" : "commit_requires_refresh");
    if (pending && !preserved) {
      /* Lower-level edits use native detail-preserving reshape at Commit. Reattach
       * its newly stored layer data and refresh the current CCG before capturing
       * a new stroke reference. This runs before stroke cache/Undo initialization.
       * Keep the established maximum-level preservation requirement unchanged. */
      if (!multires_refresh_sculpt_ccg(&object, mmd) ||
          object.runtime->sculpt_session != ss || ss->subdiv_ccg != ccg)
      {
        BKE_report(reports, RPT_ERROR, "Cannot refresh Multires after sculpt Commit");
        return false;
      }
      profile.mark("refresh_ccg");
    }
  }
  layer = bke::multires_layers::active(*mmd);
  if (!ccg->subdiv || !layer || !layer->disps) {
    BKE_report(reports, RPT_ERROR, "Delta Smooth requires valid active-layer grids and an evaluator");
    return false;
  }
  State &s = state();
  if (!bind_grid_directory(s, *layer, *ccg) ||
      !valid_base_directory(*layer, *id_cast<Mesh *>(object.data))) {
    reset(); BKE_report(reports, RPT_ERROR, "Delta Smooth found invalid layer storage extent");
    return false;
  }
  s.ptex = bke::subdiv::face_ptex_offset_get(ccg->subdiv);
  if (s.ptex.size() != ccg->faces.size() + 1) { reset(); return false; }
  s.stored_grid_size = bke::subdiv::grid_size_from_level(layer->level);
  s.sample_stride = (s.stored_grid_size - 1) / (ccg->grid_size - 1);
  if (s.sample_stride < 1 ||
      (ccg->grid_size - 1) * s.sample_stride != s.stored_grid_size - 1)
  { reset(); return false; }
  s.object = &object; s.ccg = ccg; s.layer = layer; s.layer_strength = layer->strength;
  s.persistent_coarse_reference = coarse_reference;
  s.raw_offsets.configure(ccg->grid_area);
  s.reference.configure(ccg->grid_area);
  const char *reuse = std::getenv("BLENDER_SCULPT_DELTA_PREPARE_REUSE");
  s.reuse_prepared = !reuse || reuse[0] != '0';
  if (!prepare_base_delta(s, object)) {
    reset();
    BKE_report(reports, RPT_ERROR, "Cannot prepare L0 layer isolation; requires a finite compatible cage and Multires first in the modifier stack");
    return false;
  }
  s.ready = true;
  std::fprintf(stderr, "[LAYER_DELTA_SMOOTH_V01] begin level=%d strength=%.6f pending_commit=%d persistent_reference=%d\n",
               ccg->level, layer->strength, int(pending), int(coarse_reference));
  return true;
}
/* Evaluator calls and all map insertions stay serial. Workers only read captured references. */
/* Optional scratch is shared only by callers sampling the same CCG coordinate.
 * It is local to that sample, never retained across layer edits or strokes. */
inline bool raw_offset(State &s, const int index, float3 &out,
                       float3x3 *shared_tangent = nullptr, bool *shared_tangent_ready = nullptr)
{
  const auto invalid = [&](const char *reason) {
    s.ready = false;
    std::fprintf(stderr, "[LAYER_OFFSET] stopped=%s\n", reason);
    return false;
  };
  const SubdivCCG &ccg = *s.ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  if (index < 0 || index >= ccg.positions.size()) { return invalid("sample_index"); }
  const SubdivCCGCoord coord = SubdivCCGCoord::from_index(key, index);
  if (!validate_grid(s, coord.grid_index)) { return invalid("grid_extent"); }
  s.raw_offsets.configure(s.ccg->grid_area);
  if (const float3 *p = s.raw_offsets.lookup_or_promote(index)) { out = *p; return true; }
  const MDisps &grid = s.grid_directory[coord.grid_index];
  /* Multires grids are nested dyadic lattices. Every current-level sample is
   * exactly a stored-level sample: use an integer stride, no layer resampling,
   * no bilinear rounding and no downsampling of persistent high detail. */
  const int stored_x = int(coord.x) * s.sample_stride;
  const int stored_y = int(coord.y) * s.sample_stride;
  float3 delta(0.0f);
  if (grid.disps) {
    const float *sample = grid.disps[stored_y * s.stored_grid_size + stored_x];
    delta = float3(sample[0], sample[1], sample[2]) * s.layer->strength;
    if (!finite(delta)) { return invalid("nonfinite_layer_sample"); }
  }
  /* PERF03: implicit-zero or numerically zero weighted delta and no L0
   * reference already imply the exact old positive-zero base offset.
   * Keep validation and the cache write; skip only unused UV/face mapping. */
  if (delta == float3(0.0f) && !s.base_delta_reference) {
    out = float3(0.0f);
    s.raw_offsets.add(index, out);
    return true;
  }
  const int face_index = BKE_subdiv_ccg_grid_to_face_index(ccg, coord.grid_index);
  const IndexRange face = ccg.faces[face_index];
  const int corner = coord.grid_index - face.start();
  const float gu = float(coord.x) / float(key.grid_size - 1);
  const float gv = float(coord.y) / float(key.grid_size - 1);
  const bool quad = face.size() == 4;
  const int ptex = s.ptex[face_index] + (quad ? 0 : corner);
  float u, v;
  if (quad) { bke::subdiv::rotate_grid_to_quad(corner, gu, gv, &u, &v); }
  else { bke::subdiv::grid_uv_to_ptex_face_uv(gu, gv, &u, &v); }
  const float3 base_offset = s.base_delta_reference ?
      bke::multires_layers::smooth_l0_reference_sample(*s.base_delta_reference, ptex, u, v) :
      float3(0.0f);
  if (!finite(base_offset)) { return invalid("nonfinite_base_offset"); }
  if (delta == float3(0.0f)) {
    out = base_offset; s.raw_offsets.add(index, out); return true;
  }
  float3x3 local_tangent;
  float3x3 &tangent = shared_tangent ? *shared_tangent : local_tangent;
  if (!shared_tangent_ready || !*shared_tangent_ready) {
    float3 P, du, dv;
    bke::subdiv::eval_limit_point_and_derivatives(ccg.subdiv, ptex, u, v, P, du, dv);
    BKE_multires_construct_tangent_matrix(tangent, du, dv, quad ? corner : 0);
    if (shared_tangent_ready) { *shared_tangent_ready = true; }
  }
  out = base_offset + math::transform_direction(tangent, delta);
  if (!finite(out)) { return invalid("nonfinite_offset"); }
  s.raw_offsets.add(index, out);
  return true;
}
inline bool raw_offset(const int index, float3 &out)
{
  return raw_offset(state(), index, out);
}
/* Evaluate the committed surface, never the live coordinates being edited. */
inline bool persistent_position(State &s, const int index, float3 &out)
{
  const SubdivCCG &ccg = *s.ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const SubdivCCGCoord coord = SubdivCCGCoord::from_index(key, index);
  const int face_index = BKE_subdiv_ccg_grid_to_face_index(ccg, coord.grid_index);
  const IndexRange face = ccg.faces[face_index];
  const int corner = coord.grid_index - face.start();
  const float gu = float(coord.x) / float(key.grid_size - 1);
  const float gv = float(coord.y) / float(key.grid_size - 1);
  const bool quad = face.size() == 4;
  const int ptex = s.ptex[face_index] + (quad ? 0 : corner);
  float u, v;
  if (quad) { bke::subdiv::rotate_grid_to_quad(corner, gu, gv, &u, &v); }
  else { bke::subdiv::grid_uv_to_ptex_face_uv(gu, gv, &u, &v); }
  out = bke::subdiv::eval_final_point(ccg.subdiv, ptex, u, v);
  return finite(out);
}
inline bool capture(const int index)
{
  State &s = state();
  if (s.reference.lookup_or_promote(index)) { return true; }
  const SubdivCCG &ccg = *s.ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const SubdivCCGCoord coord = SubdivCCGCoord::from_index(key, index);
  SubdivCCGNeighbors neighbors;
  if (coord.x == 0 || coord.y == 0 || coord.x == key.grid_size - 1 ||
      coord.y == key.grid_size - 1) {
    BKE_subdiv_ccg_neighbor_coords_get(ccg, coord, true, neighbors);
  }
  else { neighbors.num_duplicates = 0; }
  Vector<int, 16> aliases;
  aliases.append(index);
  for (const SubdivCCGCoord duplicate : neighbors.duplicates()) {
    aliases.append(duplicate.to_index(key));
  }
  /* Identical accumulation order on every copy of a stitched physical sample. */
  std::sort(aliases.begin(), aliases.end());
  float3 offset(0.0f), persistent(0.0f);
  for (const int alias : aliases) {
    float3 other;
    if (!raw_offset(alias, other)) { return false; }
    offset += other;
    if (s.persistent_coarse_reference) {
      float3 point;
      if (!persistent_position(s, alias, point)) { return fail("nonfinite_persistent_reference"); }
      persistent += point;
    }
  }
  offset /= float(aliases.size());
  const float3 surface = s.persistent_coarse_reference ?
      persistent / float(aliases.size()) : ccg.positions[index];
  const float3 ref = surface - offset;
  if (!finite(ref)) { return fail("nonfinite_reference"); }
  s.reference.add(index, ref);
  return true;
}
/* Called before the main brush action too: Auto Smooth must retain its newly drawn delta. */
inline bool prepare_region(Object &object, const IndexMask &node_mask)
{
  State &s = state();
  if (s.object != &object) { return true; }
  if (!s.ready) { return false; }
  if (s.mesh_l0) { return true; }
  if (object.runtime->sculpt_session->subdiv_ccg != s.ccg) { return fail("surface_changed"); }
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*s.ccg);
  bke::sculpt_cold_v01::Scope profile("smooth.prepare_region", &object);
  /* Promote only grids in the node mask, never the external neighbor halo. */
  node_mask.foreach_index([&](const int n) {
    for (const int grid : nodes[n].grids()) {
      s.raw_offsets.prepare_grid(grid);
      s.reference.prepare_grid(grid);
    }
  });
  bool ok = true;
  node_mask.foreach_index([&](const int n) {
    if (!ok) { return; }
    for (const int grid : nodes[n].grids()) {
      if (s.reuse_prepared && s.prepared_grids.contains(grid)) { continue; }
      for (int j = 0; j < key.grid_area; j++) {
        if (!capture(grid * key.grid_area + j)) { ok = false; return; }
      }
      /* Only perimeter samples can require a neighbor outside this grid.
       * Keep the original row-major visitation order, without scanning the
       * entire interior a second time. At L7 this is 256 vs 4225 candidates. */
      const auto capture_border = [&](const int x, const int y) {
        const SubdivCCGCoord coord{grid, short(x), short(y)};
        SubdivCCGNeighbors neighbors;
        BKE_subdiv_ccg_neighbor_coords_get(*s.ccg, coord, false, neighbors);
        for (const SubdivCCGCoord neighbor : neighbors.coords) {
          if (!capture(neighbor.to_index(key))) { return false; }
        }
        return true;
      };
      const int last = key.grid_size - 1;
      for (int y = 0; y < key.grid_size; y++) {
        const int stride = (y == 0 || y == last) ? 1 : last;
        for (int x = 0; x < key.grid_size; x += stride) {
          if (!capture_border(x, y)) { ok = false; return; }
        }
      }
      if (ok && s.reuse_prepared) { s.prepared_grids.add(grid); }
    }
  });
  return ok;
}
#ifdef WITH_STABLE01_SMOOTH_WARP
/* Called only at the pre-action hook, never by the post-action delta brush.
 * Ordinary prepare_region has captured the full candidate grids already.
 * Their perimeter seeds cover every possible external two-ring read, including
 * seam aliases; halo-only grids stay sparse. On a budget/identity failure,
 * disable the extended route for the lifetime of this reference rather than
 * later capturing a sample that may already have been changed. */
inline bool prepare_gpu_halo_before_action(Object &object,const IndexMask &node_mask)
{
  const char *enabled=std::getenv("BLENDER_STABLE01_SMOOTH_GRIDS");
  const char *gpu=std::getenv("BLENDER_SCULPT_GPU_SMOOTH_A1");
  State &s=state();
  if (!enabled || enabled[0]!='1' || enabled[1]!='\\0' ||
      !gpu || gpu[0]!='1' || gpu[1]!='\\0' ||
      s.object!=&object || s.mesh_l0 || s.gpu_halo_disabled) return true;
  if (!s.ready || !s.ccg || object.runtime->sculpt_session->subdiv_ccg!=s.ccg)
    return fail("gpu_halo_surface");
  const auto skip=[&]() {s.gpu_halo_disabled=true;return s.ready;};
  try {
    const auto &ccg=*s.ccg;
    const CCGKey key=BKE_subdiv_ccg_key_top_level(ccg);
    const int64_t total=int64_t(ccg.grids_num)*key.grid_area;
    constexpr size_t cap=131072, edge_cap=1048576;
    if (key.grid_size<=1 || key.grid_area<=0 || total<=0 ||
        total>2147483647LL || total!=ccg.positions.size()) return skip();
    stable01_smooth::CanonicalAliases aliases(int(total),cap);
    const auto get=[&](int id,std::vector<int> &v) {
      return stable01_ccg::alias_ids(ccg,key,id,v);
    };
    const auto &pbvh=*bke::object::pbvh_get(object);
    const auto nodes=pbvh.nodes<bke::pbvh::GridsNode>();
    std::vector<int> seeds;
    bool valid=true;
    node_mask.foreach_index([&](const int ni) {
      if (!valid) return;
      for (int grid:nodes[ni].grids()) {
        if (grid<0 || grid>=ccg.grids_num) {valid=false;return;}
        const int last=key.grid_size-1;
        for (int y=0;y<key.grid_size;++y) {
          const int stride=(y==0 || y==last)?1:last;
          for (int x=0;x<key.grid_size;x+=stride) {
            int id;
            if (seeds.size()>=cap ||
                !aliases.resolve(grid*key.grid_area+y*key.grid_size+x,get,id)) {
              valid=false;return;
            }
            seeds.push_back(id);
          }
        }
      }
    });
    if (!valid) return skip();
    if (seeds.empty()) return true;
    std::sort(seeds.begin(),seeds.end());
    seeds.erase(std::unique(seeds.begin(),seeds.end()),seeds.end());
    stable01_smooth::RegionalGraph graph;
    if (!stable01_smooth::build_regional_graph(seeds,int(total),2,cap,edge_cap,
         [&](int id,std::vector<int> &row) {
           return stable01_ccg::physical_row(ccg,key,aliases,id,row);
         },graph)) return skip();
    for (int id:graph.global) for (int raw:aliases.members(id)) {
      if (!capture(raw)) {s.gpu_halo_disabled=true;return false;}
    }
    return true;
  }
  catch (...) {return skip();}
}
#endif
inline bool owns(const Object &object) { return state().object == &object; }
}  // namespace blender::ed::sculpt_paint::layer_delta_smooth_v01

