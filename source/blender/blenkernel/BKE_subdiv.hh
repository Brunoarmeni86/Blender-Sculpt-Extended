/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#pragma once

#include <array>
#include <memory>
#include <mutex>
#include <vector>

#include "BKE_multires_global_frame_cache_v01.hh"
#include "BKE_multires_global_frame_snapshot_v02.hh"
#include "BKE_multires_global_frame_binding_v02.hh"

#include "BLI_array.hh"
#include "BLI_compiler_compat.h"
#include "BLI_math_vector_types.hh"
#include "BLI_math_matrix_types.hh"

struct OpenSubdiv_Converter;
struct OpenSubdiv_Evaluator;

namespace blender {

struct Mesh;
struct MDisps;
struct MultiresModifierData;
struct MultiresSculptLayer;
namespace opensubdiv {
class TopologyRefinerImpl;
}

namespace bke::multires_fp32_compensated {
struct LowBuildShadow;
}

namespace bke::subdiv {

enum VtxBoundaryInterpolation {
  /** Do not interpolate boundaries. */
  SUBDIV_VTX_BOUNDARY_NONE,
  /** Sharpen edges. */
  SUBDIV_VTX_BOUNDARY_EDGE_ONLY,
  /** Sharpen edges and corners. */
  SUBDIV_VTX_BOUNDARY_EDGE_AND_CORNER,
};

enum FVarLinearInterpolation {
  SUBDIV_FVAR_LINEAR_INTERPOLATION_NONE,
  SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_ONLY,
  SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_AND_JUNCTIONS,
  SUBDIV_FVAR_LINEAR_INTERPOLATION_CORNERS_JUNCTIONS_AND_CONCAVE,
  SUBDIV_FVAR_LINEAR_INTERPOLATION_BOUNDARIES,
  SUBDIV_FVAR_LINEAR_INTERPOLATION_ALL,
};

struct Settings {
  /**
   * Simple subdivision corresponds to "Simple" option in the interface. When it's enabled, the
   * subdivided mesh is not "smoothed": new vertices are added uniformly on the existing surface.
   *
   * On an OpenSubdiv implementation level this translates to a subdivision scheme:
   * when is_simple is true OSD_SCHEME_BILINEAR is used, otherwise OSD_SCHEME_CATMARK.
   */
  bool is_simple;

  /**
   * This refers to an adaptive isolation when creating patches for the subdivided surface.
   *
   * When is set to false (aka uniform subdivision) fixed depth of isolation is used, which
   * allows to iteratively add more subdivisions (uniform subdivision level 2 = uniform subdivision
   * level 1 + uniform subdivision level 1). Uniform subdivisions will progressively go to a limit
   * surface.
   *
   * Adaptive isolation generates patches at a limit surface (aka as if infinite number of uniform
   * subdivisions have been applied). This setting allows to have matches normal and tangent space
   * the same independent of number of subdivisions set in modifier settings.
   */
  bool is_adaptive;

  /**
   * Corresponds to Quality option in modifier settings: higher values means the final surface
   * will be more accurately represented by patches.
   *
   * On an OpenSubdiv implementation level this is an isolation level.
   */
  int level;

  bool use_creases;

  VtxBoundaryInterpolation vtx_boundary_interpolation;
  FVarLinearInterpolation fvar_linear_interpolation;
};

/**
 * \note Order of enumerators MUST match order of values in SubdivStats.
 */
enum StatsValue {
  SUBDIV_STATS_TOPOLOGY_REFINER_CREATION_TIME = 0,
  SUBDIV_STATS_SUBDIV_TO_MESH,
  SUBDIV_STATS_SUBDIV_TO_MESH_GEOMETRY,
  SUBDIV_STATS_EVALUATOR_CREATE,
  SUBDIV_STATS_EVALUATOR_REFINE,
  SUBDIV_STATS_SUBDIV_TO_CCG,
  SUBDIV_STATS_SUBDIV_TO_CCG_ELEMENTS,
  SUBDIV_STATS_TOPOLOGY_COMPARE,

  NUM_SUBDIV_STATS_VALUES,
};

struct SubdivStats {
  union {
    struct {
      /**
       * Time spent on creating topology refiner, which includes time
       * spend on conversion from Blender data to OpenSubdiv data, and
       * time spent on topology orientation on OpenSubdiv C-API side.
       */
      double topology_refiner_creation_time;
      /** Total time spent in #bke::subdiv::subdiv_to_mesh(). */
      double subdiv_to_mesh_time;
      /** Geometry (mesh vertices) creation time during SUBDIV_TO_MESH. */
      double subdiv_to_mesh_geometry_time;
      /** Time spent on evaluator creation from topology refiner. */
      double evaluator_creation_time;
      /** Time spent on evaluator->refine(). */
      double evaluator_refine_time;
      /** Total time spent on whole CCG creation. */
      double subdiv_to_ccg_time;
      /** Time spent on CCG elements evaluation/initialization. */
      double subdiv_to_ccg_elements_time;
      /** Time spent on CCG elements evaluation/initialization. */
      double topology_compare_time;
    };
    double values_[NUM_SUBDIV_STATS_VALUES];
  };

  /**
   * Per-value timestamp on when corresponding stats_begin() was
   * called.
   */
  double begin_timestamp_[NUM_SUBDIV_STATS_VALUES];
};

/** Functor which evaluates displacement at a given (u, v) of given ptex face. */
struct Displacement {
  /**
   * Initialize displacement evaluator.
   *
   * Is called right before evaluation is actually needed. This allows to do
   * some lazy initialization, like allocate evaluator from a main thread but
   * then do actual evaluation from background job.
   */
  void (*initialize)(Displacement *displacement);

  /**
   * Return displacement which is to be added to the original coordinate.
   *
   * \note This function is supposed to return "continuous" displacement for
   * each pf PTex faces created for special (non-quad) face. This means,
   * if displacement is stored on per-corner manner (like MDisps for multires)
   * this is up the displacement implementation to average boundaries of the
   * displacement grids if needed.
   *
   * Averaging of displacement for vertices created for over coarse vertices
   * and edges is done by subdiv code.
   */
  void (*eval_displacement)(Displacement *displacement,
                            int ptex_face_index,
                            float u,
                            float v,
                            const float3 &dPdu,
                            const float3 &dPdv,
                            float3 &r_D);

  /** Free the data, not the evaluator itself. */
  void (*free)(Displacement *displacement);

  void *user_data;
};

/**
 * This structure contains everything needed to construct subdivided surface.
 * It does not specify storage, memory layout or anything else.
 * It is possible to create different storage's (like, grid based CPU side
 * buffers, GPU subdivision mesh, CPU side fully qualified mesh) from the same
 * Subdiv structure.
 */
struct SharedCpuTopologyS02;

/* S08-E: immutable raw limit-surface samples only. No displacement, mask,
 * normal, stitched position, Mesh pointer or master/view authority. */
struct LimitSampleS08 {
  float3 p, du, dv;
};
struct LimitSampleCacheS08 {
  Array<float3> cage;
  Array<int> corner_verts, face_offsets;
  const void *prepared_identity = nullptr; /* Identity only, never dereferenced. */
  int side = 0, grids = 0, total_grids = 0, built_level = -1;
  Array<LimitSampleS08> samples;
};

/* RC2 Q05A: exact-input raw position witness for a fresh detached descriptor.
 * No payload, topology, layer strength, or publication authority. */
struct MultiresRawPositionCorrection {
  int ptex;
  float u, v;
  float3 expected, delta;
  /* Q06F: zero selects the existing post-sum shadow. Nonzero selects a
   * weighted low term before final rounding; fixed snapshot only. */
  float weighted_low_strength = 0.0f;

  bool key_less(const MultiresRawPositionCorrection &other) const
  {
    if (ptex != other.ptex) return ptex < other.ptex;
    if (u != other.u) return u < other.u;
    return v < other.v;
  }
};

/* Q07A/B: a low component in the native layer corner/sample tangent frame.
 * This descriptor-only witness borrows the detached active directory.
 * No PTEX target coordinates or final position overrides are stored. */
struct MultiresTangentLowCorrection {
  uint64_t slot;
  float3 low;
};

/* Q07E4: immutable sparse face index for a detached reference descriptor.
 * Directory pointer is borrowed from the private modifier for its lifetime.
 * UID/corner/high-bit admission is completed before attaching this index. */
struct MultiresBoundResidual {
  int ptex;
  int ordinal;
  const MDisps *directory;
  uint64_t slot;
  float3 low;
};

/* Contiguous range of one PTEX face / layer in the immutable sparse
 * residual array. Built once on the detached descriptor, not per sample. */
struct MultiresBoundResidualRange {
  int ptex;
  int begin;
  int end;
};

struct Subdiv {
  /**
   * Settings this subdivision surface is created for.
   *
   * It is read-only after assignment in `BKE_subdiv_new_from_FOO()`.
   */
  Settings settings;
  /**
   * Topology refiner includes all the glue logic to feed Blender side
   * topology to OpenSubdiv. It can be shared by both evaluator and GL mesh drawer.
   */
  opensubdiv::TopologyRefinerImpl *topology_refiner;
  /** CPU side evaluator. */
  OpenSubdiv_Evaluator *evaluator;
  /* R08 shadow frames belong to this exact numeric descriptor, not to
   * shared topology or displacement storage. */
  multires_global_frame_v01::Revision global_frame_revision;
  std::shared_ptr<const multires_global_frame_v01::Cache> global_frame_shadow;
  std::shared_ptr<const multires_global_frame_v02::CageSnapshot> global_cage_snapshot_v02;
  /* Descriptor-local topology witness; never transferred through S02 yet. */
  std::shared_ptr<const multires_global_frame_v02::GeometryIdentity> global_geometry_identity_v02;
  std::unique_ptr<const multires_global_frame_v02::FrameBinding> global_frame_binding_v02;
  void invalidate_global_frame_v01()
  {
    global_frame_binding_v02.reset();
    global_cage_snapshot_v02.reset();
    global_frame_shadow.reset();
    global_frame_revision.invalidate();
  }
  /** Optional displacement evaluator. */
  Displacement *displacement_evaluator;
  /** Statistics for debugging. */
  SubdivStats stats;

  /** Cached values, are not supposed to be accessed directly. */
  struct {
    /**
     * Indexed by base face index, element indicates total number of ptex
     * faces created for preceding base faces. This also stores the final
     * ptex offset (the total number of PTex faces) at the end of the array
     * so that algorithms can compute the number of ptex faces for a given
     * face by computing the delta with the offset for the next face without
     * using a separate data structure, e.g.:
     *
     * `const int num_face_ptex_faces = face_ptex_offset[i + 1] - face_ptex_offset[i];`
     *
     * In total this array has a size of `num base faces + 1`.
     */
    Array<int> face_ptex_offset;
  } cache_;

  /** One inactive CPU numeric evaluator, owned by this exact topology descriptor.
   * Shape Key preparation overwrites all coarse inputs before using it.
   * Never aliases the published evaluator and never owns the topology refiner. */
  OpenSubdiv_Evaluator *shape_key_spare_evaluator = nullptr;

  /** Optional owner of CPU-only topology and prepared Far assets. A non-null
   * owner makes topology_refiner an alias, never a separately deleted pointer.
   * Does not own an evaluator, displacement, Mesh or CCG. */
  std::shared_ptr<const SharedCpuTopologyS02> shared_cpu_topology_s02;
  /* Operational experiment: opt in only from the ordinary Sculpt CCG caller.
   * Never changes the numeric/displacement evaluator ownership contract. */
  bool request_prepared_cpu_assets_s02 = false;
  /* Default numerical work scheduling/scratch policy is scoped to the ordinary
   * Sculpt CCG. Detached witnesses and corrected readers keep legacy defaults. */
  bool operational_sculpt_ccg = false;
  /* Transferred through the topology-only runtime entry; never consulted
   * by ordinary existing-CCG reevaluation or regional sculpt writers. */
  std::shared_ptr<const LimitSampleCacheS08> limit_samples_s08;

  /* Empty in all ordinary descriptors. Set only by the independent RC2 full witness. */
  Array<MultiresRawPositionCorrection> rc2_raw_position_shadow;
  Array<MultiresTangentLowCorrection> rc2_tangent_low_shadow;
  const MDisps *rc2_tangent_low_directory = nullptr;
  int rc2_tangent_low_area = 0;
  Array<MultiresBoundResidual> rc2_bound_residuals;
  Array<MultiresBoundResidualRange> rc2_bound_residual_ranges;
  int rc2_bound_residual_area = 0;
  /* Explicit correction/reference binding: do not use High-only CCG batches. */
  bool rc2_force_scalar = false;
  /* Borrowed only for one synchronous detached full-reference CCG build. */
  multires_fp32_compensated::LowBuildShadow *rc2_fp32_low_audit = nullptr;
};

/* -------------------------------------------------------------------- */
/** \name Module
 * \{ */

/* (De)initialize the entire subdivision surface module. */
void init();
void exit();

/** \} */

/* -------------------------------------------------------------------- */
/** \name Conversion helpers.
 * \{ */

/**
 * \note uv_smooth is #eSubsurfUVSmooth.
 */
FVarLinearInterpolation fvar_interpolation_from_uv_smooth(int uv_smooth);

VtxBoundaryInterpolation vtx_boundary_interpolation_from_subsurf(int boundary_smooth);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Statistics
 * \{ */

void stats_init(SubdivStats *stats);

void stats_begin(SubdivStats *stats, StatsValue value);
void stats_end(SubdivStats *stats, StatsValue value);

void stats_reset(SubdivStats *stats, StatsValue value);

void stats_print(const SubdivStats *stats);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Settings
 * \{ */

bool settings_equal(const Settings *settings_a, const Settings *settings_b);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Construction
 * \{ */

/**
 * Construct new subdivision surface descriptor, from scratch, using given
 * settings and topology.
 */
Subdiv *new_from_converter(const Settings *settings, OpenSubdiv_Converter *converter);
Subdiv *new_from_mesh(const Settings *settings, const Mesh *mesh);

/**
 * Similar to above, but will not re-create descriptor if it was created for the
 * same settings and topology.
 * If settings or topology did change, the existing descriptor is freed and a
 * new one is created from scratch.
 *
 * \note It is allowed to pass NULL as an existing subdivision surface
 * descriptor. This will create a new descriptor without any extra checks.
 */
Subdiv *update_from_converter(Subdiv *subdiv,
                              const Settings *settings,
                              OpenSubdiv_Converter *converter);
/** Verify an existing refiner against a current mesh without changing either. */
bool topology_matches_mesh(const Subdiv &subdiv, const Settings &settings, const Mesh &mesh);

Subdiv *update_from_mesh(Subdiv *subdiv, const Settings *settings, const Mesh *mesh);

void free(Subdiv *subdiv);

/** Release an owning descriptor's topology after its evaluators are retired. */
void release_topology(Subdiv &subdiv);

/** Experimental CPU-only topology retention. Returned descriptor owns no
 * numeric evaluator or displacement. Caller owns it through subdiv::free. */
Subdiv *retain_cpu_topology_s02(Subdiv &source, const char **r_reason = nullptr);
/** Validate current settings and converter topology before creating a new
 * independently evaluated CPU descriptor from a retained topology. */
Subdiv *new_from_retained_cpu_topology_s02(const Subdiv &retained,
                                          const Settings &settings,
                                          const Mesh &mesh);

/** True only if a separately initialized numeric evaluator actually
 * acquired the retained immutable S02 assets, not merely the topology. */
bool uses_retained_cpu_assets_perf06(const Subdiv &candidate, const Subdiv &retained);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Displacement API
 * \{ */

void displacement_attach_from_multires(Subdiv *subdiv,
                                       const Mesh *mesh,
                                       const MultiresModifierData *mmd,
                                       const float4x4 &texture_matrix = float4x4::identity());
/** RC2 diagnostic corrected view: own an independent bounded cage and
 * modifier payload for the lifetime of the displacement evaluator. Only
 * used by the explicitly admitted background fixture. Discard Subdiv on
 * refusal, as for the borrowed correction binder. */
bool displacement_attach_owned_corrected_rc2(Subdiv &subdiv,
                                              const Mesh &mesh,
                                              const MultiresModifierData &mmd,
                                              const Subdiv *previous = nullptr);
struct MultiresOwnedHighStatsRC2 {
  uint64_t copied_pages=0, shared_pages=0, copied_bytes=0, shared_bytes=0;
  uint64_t legacy_shared_pages=0, legacy_shared_bytes=0, omitted_companion_bytes=0;
  uint64_t interned_pages=0, interned_bytes=0;  /* Included in shared counts. */
};
/** Inspect only the bounded private reader lease; no master write authority. */
bool displacement_owned_high_stats_rc2(const Subdiv &subdiv, MultiresOwnedHighStatsRC2 &result);
/** Disposable RC2 fixture only. Both initialized private bindings must be
 * quiescent and have identical cage/topology inputs. Exchange the owned
 * displacement and correction indexes, not the numeric evaluator.
 * Caller verifies the resulting raw surface before either reader retires. */
bool displacement_swap_owned_corrected_rc2(Subdiv &a, Subdiv &b);
struct MultiresAxisCorrection {
  int64_t slot;
  float tangent_z;
};

/* Own the bounded correction list inside a freshly attached private binding. */
bool displacement_set_multires_axis_shadow(Subdiv &subdiv,
                                            const MultiresSculptLayer &layer,
                                            Span<MultiresAxisCorrection> corrections);

/** Explicit exact-level CPU CCG correction binding. Call before numeric
 * evaluator initialization; discard fresh binding on refusal. */
bool displacement_bind_staged_corrections(Subdiv &subdiv,
                                          const Mesh &mesh,
                                          const MultiresModifierData &mmd,
                                          bool explicit_axis = false);

/* RC2 D4D4: observation only, no claim of exclusive access or complete
 * lifetime coverage. Caller must hold the existing native owner boundary. */
struct MultiresReaderObservation {
  uint64_t generation=0;
  size_t bindings=0;
  bool registered=false, complete=false, self_matches=false;
  bool same_mesh=false, same_modifier=false;
  std::vector<uint64_t> matching;
};
bool displacement_observe_multires_readers_rc2(const Subdiv &subdiv,
                                                const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                const MultiresSculptLayer &layer,
                                                MultiresReaderObservation &result,
                                                bool whole_stack = false);
/** Observe original-layer disjointness when a disposable rebuild has
 * not produced a PBVH. At most one registered evaluator is allowed.
 * Zero means no registered evaluator. Does not confer a read lease. */
bool displacement_observe_disjoint_fixture_stack(const Mesh &mesh,
                                                  const MultiresModifierData &mmd,
                                                  const MultiresSculptLayer &layer,
                                                  uint64_t &r_generation);
/** Join the existing evaluator binding boundary for synchronous
 * Multires payload copies and file serialization in diagnostic mode.
 * Returns an unbound lock when the census is disabled. */
std::unique_lock<std::recursive_mutex> displacement_lock_multires_fixture_read();
/** Serialize one no-fail disposable payload store against evaluator
 * binding preparation and registry updates. The caller still owns master
 * lifetime, the mutation boundary and non-evaluator consumers. */
bool displacement_store_disjoint_fixture_stack(const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                const MultiresSculptLayer &layer,
                                                uint64_t expected_generation,
                                                bool (*store)(void *) noexcept,
                                                void *store_data);
/** Observe a generation by its opaque ID even after the owning CCG has
 * been retired. No dereference, no read lease, no publication authority. */
bool displacement_reader_generation_rc2(uint64_t generation, bool &registered, bool &complete);

/* RC2 D4D4: retarget an already initialized PRIVATE corrected evaluator
 * from a still-alive temporary descriptor stack to an equivalent stack.
 * Payload allocations must be identical and immutable throughout. Caller
 * owns the lifetime and exclusive access to both stacks and Subdiv. All
 * checks/allocations precede the pointer updates. No live write authority,
 * no support for changed base mesh, external data or explicit shadows. */
bool displacement_retarget_staged_corrections(Subdiv &subdiv,
                                               const Mesh &mesh,
                                               const MultiresModifierData &source,
                                               const MultiresModifierData &target);

/* T15 diagnostic evaluator on a fresh Subdiv. Borrowed descriptor array and
 * its payload must stay alive and immutable until the evaluator is freed.
 * Only local, native-base exact-level storage; no external read or write. */
bool displacement_attach_native_shadow(Subdiv *subdiv,
                                       const Mesh *mesh,
                                       const MultiresModifierData *mmd,
                                       const MDisps *grids,
                                       int grids_num);
const float4x4 *displacement_multires_texture_matrix(const Subdiv &subdiv);
/** Read the actual initialized Multires binding's procedural term, including
 * native PTEX ownership and Mask attenuation. Caller owns the live evaluator
 * boundary. No lifetime lease, no authority to write a layer. */
bool displacement_multires_texture_sample_masked_r12(Subdiv &subdiv,
                                                      int ptex_face_index,
                                                      float u,
                                                      float v,
                                                      float &r_delta);

/* STABLE01: diagnostic derivative of a raw final point for one exact-level
 * active-layer payload component. Quad-only for coupled reads; no stores,
 * no derivative of floating-point rounding, no publication authority. */
bool displacement_raw_layer_response_stable01(Subdiv &subdiv,
                                              const MDisps *active_directory,
                                              int ptex_face_index,
                                              float u,
                                              float v,
                                              int writer_grid,
                                              int writer_sample,
                                              int axis,
                                              float3 &response,
                                              bool allow_implicit_interior = false);

/* RC2-C1: structural address census of the native direct, exact-level
 * displacement reader, including its ordered same-face neighbor reads.
 * No value reads, no texture/nonquad certification, no lifetime lease. */
bool displacement_raw_read_slots_rc2(const Subdiv &subdiv,
                                     const MDisps *active_directory,
                                     int ptex_face_index,
                                     float u,
                                     float v,
                                     std::array<uint64_t, 4> &slots,
                                     int &count);

bool displacement_raw_writer_reads_rc2(const Subdiv &subdiv,
                                       const MDisps *active_directory,
                                       int ptex_face_index,
                                       float u,
                                       float v,
                                       Span<uint64_t> writers,
                                       uint32_t &writer_mask);

void displacement_detach(Subdiv *subdiv);

/** Revoke fixture reader completeness before deferred GPU destruction.
 * Does not release the binding or confer ownership of the Subdiv. */
void displacement_defer_gpu_retirement(const Subdiv &subdiv);

/** Identity-only query at an existing live-owner boundary. Does not read
 * borrowed payloads or grant a lease. */
bool displacement_borrows_multires_mesh(const Subdiv &subdiv, const Mesh &mesh);

/* T153.8: prepare an independent native-base evaluator without detaching
 * the working one. Caller owns the returned object and the quiescent
 * Subdiv/mesh lifetime; neither helper changes the active binding. */
Displacement *displacement_prepare_native_publication(Subdiv &subdiv,
                                                       const Mesh &mesh,
                                                       const MultiresModifierData &mmd,
                                                       const float4x4 &texture_matrix);
bool displacement_matches_native_publication(const Displacement *displacement,
                                              const Subdiv &subdiv,
                                              const Mesh &mesh,
                                              const MultiresModifierData &mmd);
void displacement_free_prepared(Displacement *displacement);
/** Read-only Shape Key fast-path check. Caller owns the current Subdiv and
 * mesh/modifier lifetime and has already verified topology compatibility. */
bool displacement_matches_shape_key_binding(const Subdiv &subdiv,
                                            const Mesh &mesh,
                                            const MultiresModifierData &mmd,
                                            const float4x4 &texture_matrix,
                                            const char **r_reason = nullptr);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Topology helpers
 * \{ */

/**
 * For each element in the array, this stores the total number of ptex faces up to that element,
 * with the total number of ptex faces being the last element in the array. The array is of length
 * `base face count + 1`.
 */
Span<int> face_ptex_offset_get(Subdiv *subdiv);

/** \} */

/* -------------------------------------------------------------------- */
/** \name PTex faces and grids
 * \{ */

/**
 * For a given (ptex_u, ptex_v) within a ptex face get corresponding
 * (grid_u, grid_v) within a grid.
 */
BLI_INLINE void ptex_face_uv_to_grid_uv(float ptex_u,
                                        float ptex_v,
                                        float *r_grid_u,
                                        float *r_grid_v);
BLI_INLINE float2 ptex_face_uv_to_grid_uv(const float2 &ptex_uv);

/** Inverse of above. */
BLI_INLINE void grid_uv_to_ptex_face_uv(float grid_u,
                                        float grid_v,
                                        float *r_ptex_u,
                                        float *r_ptex_v);

/**
 * For a given subdivision level (which is NOT refinement level) get size of
 * CCG grid (number of grid points on a side).
 */
BLI_INLINE int grid_size_from_level(int level);

/**
 * Find per-corner coordinate with given per-face UV coord.
 * Only handles quad and works in normalized coordinates.
 *
 * \note Output coordinates are in ptex coordinates.
 */
BLI_INLINE int rotate_quad_to_corner(float quad_u,
                                     float quad_v,
                                     float *r_corner_u,
                                     float *r_corner_v);
BLI_INLINE float2 rotate_quad_to_corner(int corner, const float2 &quad);

/**
 * Converts (u, v) coordinate from within a grid to a quad coordinate in
 * normalized ptex coordinates.
 */
BLI_INLINE void rotate_grid_to_quad(
    int corner, float grid_u, float grid_v, float *r_quad_u, float *r_quad_v);

/** Convert Blender edge crease value to OpenSubdiv sharpness. */
BLI_INLINE float crease_to_sharpness(float crease);
BLI_INLINE float sharpness_to_crease(float sharpness);

/** \} */

}  // namespace bke::subdiv
}  // namespace blender

#include "intern/subdiv_inline.hh"  // IWYU pragma: export
