/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#pragma once

#include <mutex>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <memory>

#include "BLI_bit_vector.hh"
#include "BLI_array.hh"
#include "BLI_bit_group_vector.hh"
#include "BLI_bit_span_ops.hh"
#include "BLI_index_mask_fwd.hh"
#include "BLI_offset_indices.hh"
#include "BLI_ordered_edge.hh"
#include "BLI_set.hh"
#include "BLI_span.hh"
#include "BLI_utility_mixins.hh"
#include "BLI_vector.hh"

#include "BKE_ccg.hh"
#include "BKE_multires_journal_baseline.hh"
#include "BKE_multires_sparse_prewrite.hh"
#include "BKE_multires_sparse_shadow_locks.hh"
#include "BKE_multires_seam_footprint.hh"
#include "BKE_multires_position_footprint_guard.hh"
#include "BKE_multires_lifetime_witness.hh"
#include "BKE_multires_xperf_normal_borrowed.hh"

namespace blender {

struct Mesh;
namespace bke::multires_layers::stable_reference_v01 {
class TransactionCoordinator;
}

/* Out-of-line deletion keeps the experimental runtime private to BKE. */
struct MultiresStableCoordinatorDeleter {
  void operator()(bke::multires_layers::stable_reference_v01::TransactionCoordinator *ptr) const;
};

namespace bke::subdiv {
struct Subdiv;
}

/* -------------------------------------------------------------------- */
/** \name Masks
 * \{ */

/** Functor which evaluates mask value at a given (u, v) of given ptex face. */
struct SubdivCCGMaskEvaluator {
  float (*eval_mask)(SubdivCCGMaskEvaluator *mask_evaluator,
                     int ptex_face_index,
                     float u,
                     float v);

  /** Free the data, not the evaluator itself. */
  void (*free)(SubdivCCGMaskEvaluator *mask_evaluator);

  void *user_data;
};

/** Return true if mesh has mask and evaluator can be used. */
bool BKE_subdiv_ccg_mask_init_from_paint(SubdivCCGMaskEvaluator *mask_evaluator, const Mesh *mesh);

/** \} */

/* -------------------------------------------------------------------- */
/** \name SubdivCCG.
 * \{ */

struct SubdivToCCGSettings {
  /**
   * Resolution at which regular ptex (created for quad face) are being
   * evaluated. This defines how many vertices final mesh will have: every
   * regular ptex has resolution^2 vertices. Special (irregular, or ptex
   * created for a corner of non-quad face) will have resolution of
   * `resolution - 1`.
   */
  int resolution;
  /** Denotes which extra layers to be added to CCG elements. */
  bool need_normal;
  bool need_mask;
};

struct SubdivCCGCoord {
  /** Index of the grid within SubdivCCG::grids array. */
  int grid_index;

  /** Coordinate within the grid. */
  short x, y;

  /**
   * Returns the coordinate for the index in an array sized to contain all grid vertices
   * (including duplicates).
   */
  static SubdivCCGCoord from_index(const CCGKey &key, int index)
  {
    const int grid_index = index / key.grid_area;
    const int index_in_grid = index - grid_index * key.grid_area;

    SubdivCCGCoord coord{};
    coord.grid_index = grid_index;
    coord.x = index_in_grid % key.grid_size;
    coord.y = index_in_grid / key.grid_size;

    return coord;
  }

  /**
   * Returns the index for the coordinate in an array sized to contain all grid vertices
   * (including duplicates).
   */
  int to_index(const CCGKey &key) const
  {
    return key.grid_area * this->grid_index +
           CCG_grid_xy_to_index(key.grid_size, this->x, this->y);
  }
};

/** Definition of an edge which is adjacent to at least one of the faces. */
struct SubdivCCGAdjacentEdge {
  /**
   * Indexed by adjacent face index, then by point index on the edge.
   * points to a coordinate into the grids.
   */
  Vector<Array<SubdivCCGCoord>> boundary_coords;
};

/** Definition of a vertex which is adjacent to at least one of the faces. */
struct SubdivCCGAdjacentVertex {
  /** Indexed by adjacent face index, points to a coordinate in the grids. */
  Vector<SubdivCCGCoord> corner_coords;
};

/** Representation of subdivision surface which uses CCG grids. */
struct SubdivCCG : NonCopyable {
  /* D7-C02A: single owner, empty until explicitly admitted by a native caller.
   * Never pins the CCG; access requires external native serialization. */
  std::unique_ptr<bke::multires_layers::stable_reference_v01::TransactionCoordinator,
                  MultiresStableCoordinatorDeleter> sculpt_absolute_coordinator;

  /* Native caller must hold the view alive and serialize all coordinator access.
   * Admission is not established by allocation or a lifetime generation alone. */
  bke::multires_layers::stable_reference_v01::TransactionCoordinator *
  sculpt_absolute_coordinator_ensure(bool native_admitted);
  void sculpt_absolute_coordinator_clear();

  /* Optional instance witness; does not own or pin the evaluated mesh. */
  bke::multires_journal::LifetimeWitness sculpt_lifetime_witness{
      bke::multires_journal::native_lifetime_probe_enabled() ||
      absolute_observation_enabled()};

  static bool absolute_observation_enabled()
  {
    const char *value = std::getenv("BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01");
    return value && std::strcmp(value, "1") == 0;
  }

  /* Caller must hold the native view alive and serialize access. A generation
   * identifies an instance, but does not pin the CCG or certify its contents. */
  uint64_t sculpt_absolute_view_generation() const
  {
    const auto state = sculpt_lifetime_witness.observe().lock();
    return state && state->alive.load(std::memory_order_acquire) ? state->generation : 0;
  }
  /**
   * This is a subdivision surface this CCG was created for.
   *
   * TODO(sergey): Make sure the whole descriptor is valid, including all the
   * displacement attached to the surface.
   */
  bke::subdiv::Subdiv *subdiv = nullptr;
  /** Owned localized evaluation cage, originally used for private L0
   * layer composition. Also accepts the temporary input of the regular
   * modifier pipeline when the displacement evaluator borrows it.
   * Never the persistent Mesh or CCG carrier. Destroy after Subdiv. */
  Mesh *owned_l0_evaluation_cage = nullptr;
  /**
   * A level at which geometry was subdivided. This is what defines grid
   * resolution. It is NOT the topology refinement level.
   */
  int level = -1;
  /**
   * Resolution of grid. All grids have matching resolution, and resolution
   * is same as ptex created for non-quad faces.
   */
  int grid_size = -1;
  /** The number of vertices in each grid (grid_size ^2). */
  int grid_area = -1;
  /** The number of grids (face corners) in the geometry (#faces.total_size()). */
  int grids_num = -1;
  /* SCULPT_EXACT_DIRTY_GRIDS_V1
   * Exact Multires sculpt position footprint. Translation-based grid writers record
   * only grids that received a non-zero displacement. PBVH node expansion remains
   * the conservative fallback for writers that do not participate in this journal. */
  mutable std::mutex sculpt_dirty_position_grids_mutex;
  /* ABS01-F06-A: observation only until every native coordinate writer is
   * covered. Protected by the journal mutex. Zero is permanently unavailable
   * after overflow. Never use this counter alone as a cache admission proof. */
  uint64_t sculpt_absolute_surface_epoch = 1;

  /* Observational composition receipt, independent of coordinate stores.
   * Same journal lock and overflow contract. Not authoritative until all
   * composition writers and CCG lifetime boundaries have been audited. */
  uint64_t sculpt_absolute_composition_epoch = 1;

  /* D7-C04A: sticky external-write notification under the journal mutex.
   * Parallel writers never touch or destroy the coordinator. Only a serialized
   * native consumer may acknowledge this notification after revocation. */
  bool sculpt_absolute_external_write_pending = false;
  /* Serialized coordinator owner only; zero means no captured payload. */
  uint64_t sculpt_absolute_captured_payload_revision = 0;

  /* A view may supply its initial reference once. A failed or revoked
   * capture must not silently rebase on an incrementally edited surface.
   * Access is restricted to the serialized coordinator owner. */
  bool sculpt_absolute_capture_attempted = false;

  bool sculpt_absolute_claim_initial_capture()
  {
    if (sculpt_absolute_capture_attempted ||
        sculpt_absolute_view_generation() == 0 ||
        sculpt_absolute_external_write_observed()) {
      return false;
    }
    sculpt_absolute_capture_attempted = true;
    return true;
  }


  bool sculpt_absolute_external_write_observed() const
  {
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    return sculpt_absolute_external_write_pending;
  }


  /* D7-C04B1: observation of a completed direct-delta writer, not an
   * authorization or a proof of exclusive access. Journal mutex protected.
   * Zero serial after overflow permanently disables this receipt. */
  struct AbsoluteDirectWriteReceipt {
    uint64_t serial = 1;
    uint64_t view_generation = 0;
    uint64_t layer_uid = 0;
    int64_t grids = 0;
    int64_t samples = 0;
  };
  struct AbsoluteStitchReceipt {
    uint64_t serial = 1;
    uint64_t view_generation = 0;
    int64_t faces = 0;
  };
  AbsoluteStitchReceipt sculpt_absolute_stitch_receipt;

  AbsoluteStitchReceipt sculpt_absolute_stitch_snapshot() const
  {
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    return sculpt_absolute_stitch_receipt;
  }

  void sculpt_absolute_stitch_completed(const int64_t faces)
  {
    if (!absolute_observation_enabled() || faces <= 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    auto &receipt = sculpt_absolute_stitch_receipt;
    if (receipt.serial != 0) {
      ++receipt.serial;
    }
    receipt.view_generation = sculpt_absolute_view_generation();
    receipt.faces = faces;
  }

  /* Diagnostic receipt only: does not grant writer authority or clear
   * the sticky external-write observation. */
  struct AbsoluteReconstructionReceipt {
    uint64_t serial = 1;
    uint64_t view_generation = 0;
    int64_t faces = 0;
    uint64_t surface_epoch = 0;
  };
  AbsoluteReconstructionReceipt sculpt_absolute_reconstruction_receipt;

  AbsoluteReconstructionReceipt sculpt_absolute_reconstruction_snapshot() const
  {
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    return sculpt_absolute_reconstruction_receipt;
  }

  void sculpt_absolute_reconstruction_completed(const int64_t faces)
  {
    if (!absolute_observation_enabled() || faces <= 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    auto &receipt = sculpt_absolute_reconstruction_receipt;
    if (receipt.serial != 0) {
      ++receipt.serial;
    }
    receipt.view_generation = sculpt_absolute_view_generation();
    receipt.faces = faces;
    receipt.surface_epoch = sculpt_absolute_surface_epoch;
  }

  AbsoluteDirectWriteReceipt sculpt_absolute_direct_write;

  AbsoluteDirectWriteReceipt sculpt_absolute_direct_write_snapshot() const
  {
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    return sculpt_absolute_direct_write;
  }

  void sculpt_absolute_direct_write_completed(const uint64_t layer_uid,
                                              const int64_t grids,
                                              const int64_t samples)
  {
    if (!absolute_observation_enabled()) {
      return;
    }
    std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
    auto &receipt = sculpt_absolute_direct_write;
    if (receipt.serial != 0) {
      ++receipt.serial;
    }
    receipt.view_generation = sculpt_absolute_view_generation();
    receipt.layer_uid = layer_uid;
    receipt.grids = grids;
    receipt.samples = samples;
  }


  void sculpt_absolute_external_write_locked()
  {
    sculpt_absolute_external_write_pending = true;
  }


  void sculpt_absolute_composition_changed_locked()
  {
    if (sculpt_absolute_composition_epoch != 0) {
      ++sculpt_absolute_composition_epoch;
    }
  }

  void sculpt_absolute_surface_changed_locked()
  {
    if (sculpt_absolute_surface_epoch != 0) {
      ++sculpt_absolute_surface_epoch;
    }
  }
  Array<bool> sculpt_dirty_position_grid_flags;
  Vector<int> sculpt_dirty_position_grids;
  /* T15 shadow observation only; protected by the same journal mutex. */
  mutable bke::multires_journal::RuntimeObservation sculpt_journal_observation;
  /* Optional single-owner diagnostic baseline, never a geometry authority. */
  mutable bke::multires_journal::Baseline sculpt_journal_baseline;
  /* T153.9A shadow only. Access under the same journal mutex; never used
   * to authorize a write or replace the independent global baseline. */
  mutable bke::multires_journal::SparsePrewrite sculpt_sparse_prewrite;
  bke::multires_journal::SparseShadowLocks sculpt_sparse_shadow_locks;


  /* SCULPT_EXACT_DIRTY_SAMPLES_V1_1
   * One bit per CCG position sample. The writer sets only samples that
   * actually receive a non-zero translation. Protected by the existing
   * sculpt_dirty_position_grids_mutex. */
  BitVector<> sculpt_dirty_position_sample_flags;
  /* Invalid seam or position footprint forces conservative full publication.
   * Sticky until successful publication consumes the pending journal. */
  bool sculpt_seam_footprint_invalid = false;

  /* E2-01: caller holds sculpt_dirty_position_grids_mutex. Called before
   * modifying exact journal storage, after native coordinate stores. Retain
   * old evidence and original snapshots on refusal; invalidate their use as
   * a regional proof. The outer native writer still tags dirty/PBVH state.
   * Not a guard on CCG lifetime or the coordinate store itself. */
  bool sculpt_position_footprint_merge_allowed_locked()
  {
    /* ABS01-F06-B2: observe native stores even if footprint admission fails.
     * This is a post-store observation, not a pre-write barrier. */
    sculpt_absolute_surface_changed_locked();
    if (absolute_observation_enabled()) {
      sculpt_absolute_external_write_locked();
    }
    using namespace bke::multires_journal;
    if (position_footprint_merge(grids_num,
                                 positions.size(),
                                 grid_area,
                                 sculpt_dirty_position_grid_flags.size(),
                                 sculpt_dirty_position_sample_flags.size(),
                                 sculpt_dirty_position_grids.size(),
                                 sculpt_seam_footprint_invalid) != FootprintMerge::PreserveInvalid)
    {
      return true;
    }
    sculpt_seam_footprint_invalid = true;
    sculpt_region_covered_window = 0;
    sculpt_region_changed_samples = 0;
    if (runtime_enabled()) {
      sculpt_journal_observation.record(Writer::Untracked);
    }
    if (sparse_prewrite_shadow_enabled()) {
      sculpt_sparse_prewrite.unknown_before_write();
    }
    return false;
  }

  /* T153.3C: diagnostic incidence index, owned by this CCG (never by a global
   * pointer map). Reuse additionally requires the same owner/view and exact
   * coarse corner topology. Only the quiescent Shadow planner consumes it. */
  struct SculptRegionIndex {
    uint64_t owner = 0, view = 0;
    const Mesh *mesh = nullptr;
    const bke::subdiv::Subdiv *subdiv = nullptr;
    int level = -1, side = 0, grids = 0, edges = 0, verts = 0;
    Array<int> grid_face, grid_edge, grid_vertex;
    Array<int> corner_edges, corner_verts;
  };
  std::mutex sculpt_region_index_mutex;
  std::unique_ptr<SculptRegionIndex> sculpt_region_index;
  /* T153.4: proof belongs to the exact same quiescent baseline interval.
   * Neither the journal nor an unchanged pointer is sufficient on its own. */
  mutable uint64_t sculpt_region_covered_window = 0;
  mutable uint64_t sculpt_region_changed_samples = 0;
  /* PERF03: diagnostic active-layer window, separate from native-base
   * publication evidence. Recipe hashes and master observations can revoke
   * the observation but cannot establish persistent write authority. */
  struct SculptLayerObservation {
    uint64_t window = 0, recipe = 0;
    uint64_t layout = 0, displacement = 0, layer_payload = 0;
  };
  mutable SculptLayerObservation sculpt_layer_observation;
  struct SculptRegionPublication {
    uint64_t window = 0;
    uintptr_t layer_data = 0, sharing = 0;
    int64_t version = 0;
    const Mesh *mesh = nullptr;
    const bke::subdiv::Subdiv *subdiv = nullptr;
    Array<float3> coarse_positions;
    Array<int2> coarse_edges;
    Array<int> corner_edges, corner_verts, face_offsets;
  };
  std::unique_ptr<SculptRegionPublication> sculpt_region_publication;
  uint64_t sculpt_region_verified_owner = 0, sculpt_region_verified_view = 0;
  /**
   * Positions represent limit surface, with displacement applied. The vertices in each grid are
   * stored in contiguous chunks of size #grid_area in the same order.
   */
  Array<float3> positions;
  /* PERF02-B1: migrate known unrestricted sculpt writers here. This is
   * not a closed access boundary yet: positions remains public. Keep the
   * historical observation behavior; only the staged diagnostic additionally
   * revokes the exact footprint before granting unrestricted write access.
   * Caller must hold the native mutation/lifetime boundary, not the journal
   * mutex. Returned span must not survive the operation. */
  MutableSpan<float3> positions_for_untracked_sculpt_write(
      const bke::multires_journal::Writer writer)
  {
    using namespace bke::multires_journal;
    const char *perf02 = std::getenv("BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02");
    const bool revoke = perf02 && std::strcmp(perf02, "1") == 0;
    const bool observe = runtime_enabled();
    const bool shadow = sparse_prewrite_shadow_enabled();
    const char *absolute = std::getenv("BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01");
    const bool absolute_observe = absolute && std::strcmp(absolute, "1") == 0;
    if (revoke || observe || shadow || absolute_observe) {
      std::lock_guard<std::mutex> lock(sculpt_dirty_position_grids_mutex);
      if (absolute_observe) {
        sculpt_absolute_surface_changed_locked();
        sculpt_absolute_external_write_locked();
      }
      if (observe) {
        sculpt_journal_observation.record(writer);
      }
      if (shadow || revoke) {
        sculpt_sparse_prewrite.unknown_before_write();
      }
      if (revoke) {
        sculpt_seam_footprint_invalid = true;
        sculpt_region_covered_window = 0;
        sculpt_region_changed_samples = 0;
      }
    }
    return positions.as_mutable_span();
  }
  /* Caller holds the metadata mutex and, in parallel shadow mode, the
   * destination shard lease across capture and the instrumented mutation.
   * Shadow never changes the legacy writer outcome. */
  void sparse_capture_grid_locked(const int grid)
  {
    using namespace bke::multires_journal;
    if (sculpt_sparse_prewrite.state() != PrewriteState::Armed) {
      return;
    }
    const Scope &bound = sculpt_sparse_prewrite.scope();
    if (grid < 0 || grid >= grids_num || grid_area <= 0 ||
        level != bound.level || grid_area != bound.area || grids_num != bound.grids ||
        positions.size() != int64_t(grids_num) * grid_area) {
      sculpt_sparse_prewrite.unknown_before_write();
      return;
    }
    sculpt_sparse_prewrite.capture_before(
        bound, grid, positions.data() + int64_t(grid) * grid_area, uint64_t(grid_area));
  }
  bke::multires_journal::SparseShadowLocks::Lease sparse_shadow_lease(int a, int b)
  {
    using namespace bke::multires_journal;
    return SparseShadowLocks::Lease(sculpt_sparse_shadow_locks,
                                    sculpt_dirty_position_grids_mutex,
                                    sparse_prewrite_shadow_enabled(),
                                    sparse_shadow_parallel_enabled(), a, b);
  }
  /** Vertex normals with the same indexing as #positions. */
  Array<float3> normals;
  /* Optional F22-I1 history. Owns only bounded derived candidates, no
   * position/normal pointers. Destroyed with this CCG. Dense stays live. */
  std::unique_ptr<bke::xperf::BorrowedNormalHistory<float3>> xperf_normal_history;

  /** F19-C1: dense read adapter for an already quiescent grid consumer.
   * The returned span is borrowed only for the existing CCG read interval.
   * No cache admission or new lifetime guarantee. Keep the dense backing
   * until all normal producers and consumers are migrated and verified. */
  Span<float3> normal_grid_for_read(const int grid) const
  {
    return normals.as_span().slice(int64_t(grid) * grid_area, grid_area);
  }

  /* F20-C3: logical indexing/count, with an explicit legacy storage
   * witness for clients that still require allocation identity.
   * Neither the count nor pointer certifies a producer revision. */
  int64_t normal_count_for_read() const
  {
    return normals.size();
  }
  float3 normal_sample_for_read(const int64_t index) const
  {
    return normals[index];
  }
  const void *normal_storage_identity_for_read() const
  {
    return normals.as_span().data();
  }
  /** Optional mask values with the same indexing as #positions. */
  Array<float> masks;

  /** Immutable coarse indexing snapshot. O(coarse faces + corners), never
   * O(dense samples). Keep the views stable across mesh cache invalidation. */
  Array<int> coarse_face_offsets_storage;
  Array<int> coarse_grid_to_face_storage;
  OffsetIndices<int> faces;
  Span<int> grid_to_face_map;

  /**
   * Edges which are adjacent to faces.
   *
   * Maps from coarse edge to a directional `grid_size` * 2 map of indices to `SubdivCCGCoord`,
   * indexed by OpenSubdiv base mesh edge.
   *
   * Used for faster grid stitching, at the cost of extra memory.
   */
  Array<SubdivCCGAdjacentEdge> adjacent_edges;

  /**
   * Vertices which are adjacent to faces.
   *
   * Maps from coarse vertex to `SubdivCCGCoord`, indexed by OpenSubdiv base mesh vertex.
   *
   * Used for faster grid stitching, at the cost of extra memory.
   */
  Array<SubdivCCGAdjacentVertex> adjacent_verts;

  /** Store the visibility of the items in each grid. If empty, everything is visible. */
  BitGroupVector<> grid_hidden;

  /* TODO(sergey): Consider adding some accessors to a "decoded" geometry,
   * to make integration with draw manager and such easy.
   */

  /* TODO(sergey): Consider adding CD layers here, so we can draw final mesh
   * from grids, and have UVs and such work.
   */

  /* Integration with sculpting. */
  /* TODO(sergey): Is this really best way to go? Kind of annoying to have
   * such use-related flags in a more or less generic structure. */
  struct {
    /** Corresponds to MULTIRES_COORDS_MODIFIED. */
    bool coords = false;
    /** Corresponds to MULTIRES_HIDDEN_MODIFIED. */
    bool hidden = false;
    /** Corresponds to MULTIRES_MASK_MODIFIED. */
    bool masks = false;
  } dirty;

  ~SubdivCCG();
};

/**
 * Create CCG representation of subdivision surface.
 *
 * \note CCG stores dense vertices in a grid-like storage. There is no edges or
 * faces information's for the high-poly surface.
 *
 * \note Subdiv is expected to be refined and ready for evaluation.
 * \note Takes ownership of subdiv on entry, including failures and unsupported builds.
 *
 * TODO(sergey): Allow some user-counter or more explicit control over who owns
 * the Subdiv. The goal should be to allow viewport GL Mesh and CCG to share
 * same Subsurf without conflicts.
 */
std::unique_ptr<SubdivCCG> BKE_subdiv_to_ccg(bke::subdiv::Subdiv &subdiv,
                                             const SubdivToCCGSettings &settings,
                                             const Mesh &coarse_mesh,
                                             SubdivCCGMaskEvaluator *mask_evaluator = nullptr,
                                             bool allow_limit_cache_s08 = false);

/**
 * Helper function, creates Mesh structure which is properly setup to use
 * grids.
 * Takes ownership of subdiv on entry, including evaluator initialization failure.
 * On success the returned mesh owns the CCG, which owns subdiv.
 * On failure returns nullptr; the caller must not access or free subdiv.
 */
Mesh *BKE_subdiv_to_ccg_mesh(bke::subdiv::Subdiv &subdiv,
                             const SubdivToCCGSettings &settings,
                             const Mesh &coarse_mesh);

/** Transfer the caller-owned temporary modifier input, if the returned CCG
 * actually borrows it. Caller must hold both live Mesh objects and must
 * release its ownership only on true. Does not accept original/shared input,
 * nested CCGs or replace an already owned private cage. */
bool BKE_subdiv_ccg_adopt_modifier_input(Mesh &result, Mesh &temporary_input);

/** Create a key for accessing grid elements at a given level. */
CCGKey BKE_subdiv_ccg_key(const SubdivCCG &subdiv_ccg, int level);
CCGKey BKE_subdiv_ccg_key_top_level(const SubdivCCG &subdiv_ccg);

/** Recalculate all normals based on grid element coordinates. */
/**
 * Re-evaluate coordinates of an existing CCG using the current Subdiv
 * displacement evaluator, without reallocating the CCG.
 * update_masks=false preserves all existing mask samples, including seams.
 * New CCG construction retains update_masks=true to initialize mask storage.
 */
bool BKE_subdiv_ccg_evaluate_existing(SubdivCCG &subdiv_ccg,
                                      blender::bke::subdiv::Subdiv &subdiv,
                                      SubdivCCGMaskEvaluator *mask_evaluator = nullptr,
                                      bool update_masks = true);

/** Retire evidence tied to the old coordinate frame before a derived write.
 * Requires the caller's existing serialized access. Preserves pending dirty footprints. */
void BKE_subdiv_ccg_invalidate_sculpt_publication(SubdivCCG &subdiv_ccg);

/** Diagnostic producer observation, not a revision or a read lease. */
void BKE_subdiv_ccg_xperf_normal_producer_observe(const SubdivCCG &ccg,
                                                const char *route,
                                                int64_t faces);

/** Collect evaluation and seam destinations at grid granularity. Includes possible
 * coordinate, normal and mask writes. Caller owns serialized access. */
bool BKE_subdiv_ccg_region_grid_footprint(const SubdivCCG &ccg,
                                         const IndexMask &face_mask,
                                         Set<int> &r_grids);

/** Diagnostic ordered position stitch group for a native slot and stage.
 * Stages 0/1: inner, 2/4: edge, 3/5: vertex. Empty group means identity.
 * Uses CCG-owned topology, no persistent HR reverse index. Serialized caller. */
bool BKE_subdiv_ccg_canonical_seam_group_perf06(const SubdivCCG &ccg,
                                              int stage,
                                              uint64_t slot,
                                              Vector<uint64_t> &r_slots,
                                              bool &r_pair);

/** Validate the regional CCG evaluation footprint before mutating evaluator controls.
 * Requires the caller's existing serialized access; not a lifetime reservation. */
bool BKE_subdiv_ccg_can_evaluate_faces_existing(
    const SubdivCCG &subdiv_ccg,
    blender::bke::subdiv::Subdiv &subdiv,
    const IndexMask &face_mask);

/** Re-evaluate only selected coarse faces of an existing CCG.
 * The caller must have refreshed the Subdiv evaluator control mesh first.
 * update_masks=false leaves every CCG mask sample untouched, including seams. */
/* Borrowed diagnostic provenance for one synchronous regional evaluation.
 * This is not a writer lease and does not authorize coordinate publication. */
struct AbsoluteRegionalObservation {
  uint64_t view_generation = 0;
  uint64_t surface_epoch = 0;
  uint64_t composition_epoch = 0;
  int64_t faces = 0;
};

bool BKE_subdiv_ccg_evaluate_faces_existing(
    SubdivCCG &subdiv_ccg,
    blender::bke::subdiv::Subdiv &subdiv,
    const IndexMask &face_mask,
    SubdivCCGMaskEvaluator *mask_evaluator = nullptr,
    bool update_masks = true,
    void (*pre_stitch_observer)(const SubdivCCG &, void *) noexcept = nullptr,
    void *observer_data = nullptr,
    const AbsoluteRegionalObservation *absolute_observation = nullptr);

/**
 * Explicit destination authority for CCG seam averaging. Positions are authoritative
 * geometry, while normals are derived. Reading positions to compute normals is
 * allowed even when position writes are forbidden.
 */
struct CCGUpdateChannels {
  bool positions;
  bool normals;
  bool masks;

  static constexpr CCGUpdateChannels legacy(const bool update_masks)
  {
    return {true, true, update_masks};
  }
  static constexpr CCGUpdateChannels normals_only()
  {
    return {false, true, false};
  }
  static constexpr CCGUpdateChannels masks_only()
  {
    return {false, false, true};
  }
};

/** Full normal recalculation. Geometry-only callers may preserve every Mask sample. */
void BKE_subdiv_ccg_recalc_normals(SubdivCCG &subdiv_ccg, bool update_masks = true);

/** Update normals of affected faces. */
void BKE_subdiv_ccg_update_normals(SubdivCCG &subdiv_ccg,
                                   const IndexMask &face_mask,
                                   bke::multires_journal::SeamWrites *writes = nullptr,
    bool update_masks = true);

/** Average grid coordinates and normals along boundaries, optionally including Mask. */
void BKE_subdiv_ccg_average_grids(SubdivCCG &subdiv_ccg, bool update_masks = true);

/** Similar to above, but only updates given faces. */
void BKE_subdiv_ccg_average_stitch_faces(SubdivCCG &subdiv_ccg,
                                         const IndexMask &face_mask,
                                         bke::multires_journal::SeamWrites *writes = nullptr,
    bool update_masks = true);

/** Experimental opt-in for callers known to write only masks. */
CCGUpdateChannels BKE_subdiv_ccg_mask_edit_channels();

/** Explicit policies; the bool overloads above retain the legacy stitching contract. */
void BKE_subdiv_ccg_recalc_normals(SubdivCCG &subdiv_ccg, CCGUpdateChannels channels);
void BKE_subdiv_ccg_update_normals(SubdivCCG &subdiv_ccg,
                                 const IndexMask &face_mask,
                                 bke::multires_journal::SeamWrites *writes,
                                 CCGUpdateChannels channels);
void BKE_subdiv_ccg_average_grids(SubdivCCG &subdiv_ccg, CCGUpdateChannels channels);
void BKE_subdiv_ccg_average_stitch_faces(SubdivCCG &subdiv_ccg,
                                       const IndexMask &face_mask,
                                       bke::multires_journal::SeamWrites *writes,
                                       CCGUpdateChannels channels);

/** Stitch positions and update normals while reusing one coarse adjacency build. */
void BKE_subdiv_ccg_stitch_update_normals_reuse(SubdivCCG &subdiv_ccg,
                                                const IndexMask &face_mask,
                                                double &r_stitch_ms,
                                                double &r_normals_ms,
    bool update_masks = true);

/** Get full-width logical geometry counters at the current subdivision level. */
void BKE_subdiv_ccg_topology_counters(const SubdivCCG &subdiv_ccg,
                                      int64_t &r_num_vertices,
                                      int64_t &r_num_edges,
                                      int64_t &r_num_faces,
                                      int64_t &r_num_loops);

using SubdivCCGNeighborCoords = Vector<SubdivCCGCoord, 256>;
struct SubdivCCGNeighbors {
  SubdivCCGNeighborCoords coords;
  int num_duplicates;

  Span<SubdivCCGCoord> unique() const
  {
    return this->coords.as_span().drop_back(num_duplicates);
  }

  Span<SubdivCCGCoord> duplicates() const
  {
    return this->coords.as_span().take_back(num_duplicates);
  }
};

void BKE_subdiv_ccg_print_coord(const char *message, const SubdivCCGCoord &coord);
bool BKE_subdiv_ccg_check_coord_valid(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord);

/* CCG element neighbors.
 *
 * Neighbors are considered:
 *
 * - For an inner elements of a grid other elements which are sharing same row or column (4
 *   neighbor elements in total).
 *
 * - For the corner element a single neighboring element on every adjacent edge, single from
 *   every grid.
 *
 * - For the boundary element two neighbor elements on the boundary (from same grid) and one
 *   element inside of every neighboring grid. */

/**
 * Get actual neighbors of the given coordinate.
 *
 * If include_duplicates is true, vertices in other grids that match
 * the current vertex are added at the end of the coords array.
 */
void BKE_subdiv_ccg_neighbor_coords_get(const SubdivCCG &subdiv_ccg,
                                        const SubdivCCGCoord &coord,
                                        bool include_duplicates,
                                        SubdivCCGNeighbors &r_neighbors);

inline int BKE_subdiv_ccg_grid_to_face_index(const SubdivCCG &subdiv_ccg, const int grid_index)
{
  return subdiv_ccg.grid_to_face_map[grid_index];
}

void BKE_subdiv_ccg_eval_limit_positions(const SubdivCCG &subdiv_ccg,
                                         const CCGKey &key,
                                         int grid_index,
                                         MutableSpan<float3> r_limit_positions);

enum class SubdivCCGAdjacencyType : int8_t {
  None,
  Vertex,
  Edge,
};

/**
 * Returns if a grid coordinates is adjacent to a coarse mesh edge, vertex or nothing. If it is
 * adjacent to an edge, r_v1 and r_v2 will be set to the two vertices of that edge. If it is
 * adjacent to a vertex, r_v1 and r_v2 will be the index of that vertex.
 */
SubdivCCGAdjacencyType BKE_subdiv_ccg_coarse_mesh_adjacency_info_get(const SubdivCCG &subdiv_ccg,
                                                                     const SubdivCCGCoord &coord,
                                                                     Span<int> corner_verts,
                                                                     OffsetIndices<int> faces,
                                                                     int &r_v1,
                                                                     int &r_v2);

/** Determines if a given grid coordinate is on a coarse mesh boundary. */
bool BKE_subdiv_ccg_coord_is_mesh_boundary(OffsetIndices<int> faces,
                                           Span<int> corner_verts,
                                           BitSpan boundary_verts,
                                           const Set<OrderedEdge> &boundary_edges,
                                           const SubdivCCG &subdiv_ccg,
                                           SubdivCCGCoord coord);

BitGroupVector<> &BKE_subdiv_ccg_grid_hidden_ensure(SubdivCCG &subdiv_ccg);
void BKE_subdiv_ccg_grid_hidden_free(SubdivCCG &subdiv_ccg);

template<typename Fn>
inline void BKE_subdiv_ccg_foreach_visible_grid_vert(const CCGKey &key,
                                                     const BitGroupVector<> &grid_hidden,
                                                     const int grid,
                                                     const Fn &fn)
{
  if (grid_hidden.is_empty()) {
    for (const int i : IndexRange(key.grid_area)) {
      fn(i);
    }
  }
  else {
    bits::foreach_0_index(grid_hidden[grid], fn);
  }
}

namespace bke::ccg {

/** Find the range of vertices in the entire geometry that are part of a single grid. */
inline IndexRange grid_range(const int grid_area, const int grid)
{
  return IndexRange(grid * grid_area, grid_area);
}
inline IndexRange grid_range(const CCGKey &key, const int grid)
{
  return grid_range(key.grid_area, grid);
}

/** Find the range of vertices in the entire geometry that are part of a single face. */
inline IndexRange face_range(const OffsetIndices<int> faces, const int grid_area, const int face)
{
  const IndexRange corners = faces[face];
  return IndexRange(corners.start() * grid_area, corners.size() * grid_area);
}
inline IndexRange face_range(const OffsetIndices<int> faces, const CCGKey &key, const int face)
{
  return face_range(faces, key.grid_area, face);
}

/** Find the vertex index in the entire geometry at a specific coordinate in a specific grid. */
inline int grid_xy_to_vert(const CCGKey &key, const int grid, const int x, const int y)
{
  return key.grid_area * grid + CCG_grid_xy_to_index(key.grid_size, x, y);
}

}  // namespace bke::ccg

/** \} */

}  // namespace blender
