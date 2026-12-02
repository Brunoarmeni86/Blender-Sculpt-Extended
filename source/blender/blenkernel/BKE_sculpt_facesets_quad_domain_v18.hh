/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

namespace blender::bke::facesets_quad_v18 {

/* A live CCG quad owns a half-open rectangle of retained quad cells.
 * This is a face-domain address, not a point sample or a triangle ID.
 * CCG levels 1..8 use sides 2..129. L0 polygons are separate adapters. */
struct QuadFootprint {
  int x = 0, y = 0, span = 0;
  constexpr bool valid() const { return span > 0; }
};

inline constexpr bool supported_side(const int side)
{
  return side >= 2 && side <= 129 && ((side - 1) & (side - 2)) == 0;
}

/* Duplicated quad layout costs four vertices per cell, independent of
 * the number of point samples. Compare before allocating any draw buffers. */
inline constexpr bool quad_layout_fits(const int side,
                                       const int grids,
                                       const unsigned long long max_vertices)
{
  if (!supported_side(side) || grids <= 0) { return false; }
  const unsigned long long per_grid = 4ULL * (side - 1) * (side - 1);
  return static_cast<unsigned long long>(grids) <= max_vertices / per_grid;
}
static_assert(quad_layout_fits(65, 6144, 100663296));
static_assert(!quad_layout_fits(65, 6144, 100663295));
static_assert(!quad_layout_fits(65, 6144, 16777216));
static_assert(!quad_layout_fits(4, 1, 100));
static_assert(!quad_layout_fits(2, 0, 100));

inline constexpr QuadFootprint footprint(const int live_side, const int master_side,
                                         const int x, const int y)
{
  if (!supported_side(live_side) || !supported_side(master_side) ||
      live_side > master_side || x < 0 || y < 0 ||
      x >= live_side - 1 || y >= live_side - 1) {
    return {};
  }
  const int span = (master_side - 1) / (live_side - 1);
  return {x * span, y * span, span};
}

/* Reversed cyclic corner neighborhoods exchange the two local axes.
 * This is a categorical permutation, not interpolation. The native caller
 * must prove the orientation and coordinate convention before using it. */
inline constexpr int transposed_cell_index(const int side, const int x, const int y)
{
  if (!supported_side(side) || x < 0 || y < 0 || x >= side - 1 || y >= side - 1) {
    return -1;
  }
  return x * (side - 1) + y;
}

static_assert(transposed_cell_index(3, 0, 1) == 1);
static_assert(transposed_cell_index(3, 1, 0) == 2);
static_assert(transposed_cell_index(129, 127, 0) == 16256);
static_assert(transposed_cell_index(3, 2, 0) == -1);

/* CCG corner grids meet on the outgoing X boundary and incoming Y
 * boundary. A reversed cyclic corner order exchanges these axes.
 * Cell indices on the boundary are half-open, unlike CCG point indices.
 * This helper is pure; native callers must validate corner identity. */
struct CornerBoundaryCell {
  int x = -1, y = -1;
};
inline constexpr CornerBoundaryCell adjacent_corner_cell(const int side,
                                                         const int edge_cell,
                                                         const bool outgoing)
{
  if (!supported_side(side) || edge_cell < 0 || edge_cell >= side - 1) {
    return {};
  }
  const int last = side - 2;
  return outgoing ? CornerBoundaryCell{last, edge_cell} :
                    CornerBoundaryCell{edge_cell, last};
}
static_assert(adjacent_corner_cell(5, 1, true).x == 3);
static_assert(adjacent_corner_cell(5, 1, true).y == 1);
static_assert(adjacent_corner_cell(5, 1, false).x == 1);
static_assert(adjacent_corner_cell(5, 1, false).y == 3);
static_assert(adjacent_corner_cell(5, 4, true).x == -1);

/* Radial seams are the ZERO axes, not the coarse-edge boundaries above.
 * Native subdiv_ccg.cc neighbor_coords_boundary_inner_get maps y=0 to
 * next corner x=0, and x=0 to previous corner y=0. Cell adjacency uses
 * the same edge interval without sharing point ownership. */
inline constexpr CornerBoundaryCell radial_boundary_cell(const int side,
                                                           const int edge_cell,
                                                           const bool next_corner)
{
  if (!supported_side(side) || edge_cell < 0 || edge_cell >= side - 1) {
    return {};
  }
  return next_corner ? CornerBoundaryCell{0, edge_cell} :
                       CornerBoundaryCell{edge_cell, 0};
}
static_assert(radial_boundary_cell(5, 2, true).x == 0);
static_assert(radial_boundary_cell(5, 2, true).y == 2);
static_assert(radial_boundary_cell(5, 2, false).x == 2);
static_assert(radial_boundary_cell(5, 2, false).y == 0);
static_assert(radial_boundary_cell(5, 4, true).x == -1);

/* Coarse edge addresses follow the native CCG edge-point ordering:
 * outgoing X=max runs from the base vertex to midpoint; incoming Y=max
 * runs from midpoint to base vertex. Reverse against the canonical edge
 * direction when the corner vertex is the opposite endpoint. */
inline constexpr int coarse_edge_cell_index(const int side, const int offset,
                                             const bool outgoing,
                                             const bool vertex_is_first)
{
  if (!supported_side(side) || offset < 0 || offset >= side - 1) {
    return -1;
  }
  const int half = side - 1;
  const int local = outgoing ? half - 1 - offset : half + offset;
  const bool aligned = outgoing ? vertex_is_first : !vertex_is_first;
  return aligned ? local : 2 * half - 1 - local;
}
static_assert(coarse_edge_cell_index(5, 0, true, true) == 3);
static_assert(coarse_edge_cell_index(5, 3, true, true) == 0);
static_assert(coarse_edge_cell_index(5, 0, false, true) == 3);
static_assert(coarse_edge_cell_index(5, 3, false, false) == 7);
static_assert(coarse_edge_cell_index(5, 4, true, true) == -1);

/* Exact categorical refinement: each destination cell inherits its parent.
 * No interpolation, diagonal ownership or destructive downsampling. */
inline constexpr int refinement_parent_index(const int old_side,
                                             const int new_side,
                                             const int x,
                                             const int y)
{
  if (!supported_side(old_side) || !supported_side(new_side) ||
      new_side < old_side || x < 0 || y < 0 ||
      x >= new_side - 1 || y >= new_side - 1) {
    return -1;
  }
  const int ratio = (new_side - 1) / (old_side - 1);
  return (y / ratio) * (old_side - 1) + x / ratio;
}

static_assert(refinement_parent_index(3, 5, 0, 0) == 0);
static_assert(refinement_parent_index(3, 5, 1, 1) == 0);
static_assert(refinement_parent_index(3, 5, 2, 1) == 1);
static_assert(refinement_parent_index(3, 5, 1, 2) == 2);
static_assert(refinement_parent_index(3, 5, 3, 3) == 3);
static_assert(refinement_parent_index(129, 129, 127, 127) == 16383);
static_assert(refinement_parent_index(5, 3, 0, 0) == -1);
static_assert(refinement_parent_index(3, 5, 4, 0) == -1);

/* Read-only legacy point-master preview. Lower-coordinate tie convention,
 * matching the old V06C experiment. Not a data migration or an authoritative
 * quad category; outer point samples and mixed regions require a later policy. */
inline constexpr int legacy_sample_index(const int live_side, const int master_side,
                                         const int x, const int y)
{
  const QuadFootprint q = footprint(live_side, master_side, x, y);
  return q.valid() ? (q.y + q.span / 2) * master_side + q.x + q.span / 2 : -1;
}

/* Conservative cell selection adapter for point-domain brush factors.
 * All four corners must pass: a rejected (hidden/masked/clipped) corner
 * cannot be bypassed by another corner. This is a selection primitive,
 * not a point-master write adapter. The caller must separately validate
 * retained-level protection before committing a coarse footprint. */
inline constexpr bool cell_selected(const float *factors,
                                    const int count,
                                    const int side,
                                    const int x,
                                    const int y,
                                    const float threshold)
{
  if (!factors || !supported_side(side) || count != side * side ||
      x < 0 || y < 0 || x >= side - 1 || y >= side - 1) {
    return false;
  }
  const int i = y * side + x;
  return factors[i] > threshold && factors[i + 1] > threshold &&
         factors[i + side] > threshold && factors[i + side + 1] > threshold;
}

namespace selection_contract {
constexpr float full[] = {1, 1, 1, 1};
constexpr float blocked[] = {1, 1, 0, 1};
static_assert(cell_selected(full, 4, 2, 0, 0, 0.5f));
static_assert(!cell_selected(blocked, 4, 2, 0, 0, 0.5f));
static_assert(!cell_selected(full, 3, 2, 0, 0, 0.5f));
static_assert(!cell_selected(full, 4, 2, 1, 0, 0.5f));
}  // namespace selection_contract

/* A mixed region is not a Face Set ID. Do not silently substitute the
 * first retained ID when reading a coarse face. Empty is an accumulator
 * identity; invalid data is absorbing, including after a mixed result. */
enum class RegionKind { Empty, Uniform, Mixed, Invalid };

struct RegionSummary {
  RegionKind kind = RegionKind::Empty;
  int id = 0;
};

inline constexpr RegionSummary from_id(const int id)
{
  return id > 0 ? RegionSummary{RegionKind::Uniform, id} :
                  RegionSummary{RegionKind::Invalid, 0};
}

inline constexpr RegionSummary merge(const RegionSummary a, const RegionSummary b)
{
  if (a.kind == RegionKind::Invalid || b.kind == RegionKind::Invalid) {
    return {RegionKind::Invalid, 0};
  }
  if (a.kind == RegionKind::Empty) { return b; }
  if (b.kind == RegionKind::Empty) { return a; }
  if (a.kind == RegionKind::Mixed || b.kind == RegionKind::Mixed || a.id != b.id) {
    return {RegionKind::Mixed, 0};
  }
  return a;
}

/* Read a legacy point footprint including its boundary samples.
 * Adjacent footprints share boundary points; this is a read-only summary,
 * never an ownership rule for writing. Mixed IDs remain explicitly mixed. */
inline constexpr RegionSummary summarize_legacy_points(const int side,
                                                       const int *ids,
                                                       const int count,
                                                       const int uniform_id,
                                                       const QuadFootprint q)
{
  if (!supported_side(side) || !q.valid() || q.x < 0 || q.y < 0 ||
      q.span >= side || q.x >= side - q.span || q.y >= side - q.span ||
      (ids ? count != side * side : count != 0)) {
    return {RegionKind::Invalid, 0};
  }
  if (!ids) { return from_id(uniform_id); }
  RegionSummary result;
  for (int y = q.y; y <= q.y + q.span; ++y) {
    for (int x = q.x; x <= q.x + q.span; ++x) {
      result = merge(result, from_id(ids[y * side + x]));
      if (result.kind == RegionKind::Invalid) { return result; }
    }
  }
  return result;
}

namespace legacy_summary_contract {
constexpr int mixed[] = {1, 1, 1, 1, 1, 2, 1, 1, 2};
static_assert(summarize_legacy_points(3, mixed, 9, 0, {0, 0, 1}).kind ==
              RegionKind::Uniform);
static_assert(summarize_legacy_points(3, mixed, 9, 0, {1, 0, 1}).kind ==
              RegionKind::Mixed);
static_assert(summarize_legacy_points(3, mixed, 9, 0, {0, 0, 2}).kind ==
              RegionKind::Mixed);
static_assert(summarize_legacy_points(3, mixed, 9, 0, {2, 0, 1}).kind ==
              RegionKind::Invalid);
}  // namespace legacy_summary_contract

/* Reference read adapter for an authoritative QUAD-domain grid, not the
 * current V17 point master. Uniform grids can omit their dense allocation.
 * Dense values are row-major (side-1)^2, not side^2. No implicit migration. */
struct QuadGridView {
  int side = 0;
  int uniform_id = 0;
  const int *ids = nullptr;
  int count = 0;
};

inline constexpr RegionSummary summarize(const QuadGridView grid, const QuadFootprint q)
{
  if (!supported_side(grid.side) || !q.valid()) { return {RegionKind::Invalid, 0}; }
  const int cells = grid.side - 1;
  if (q.x < 0 || q.y < 0 || q.span > cells ||
      q.x > cells - q.span || q.y > cells - q.span ||
      (grid.ids ? grid.count != cells * cells : grid.count != 0)) {
    return {RegionKind::Invalid, 0};
  }
  if (!grid.ids) { return from_id(grid.uniform_id); }
  RegionSummary result;
  for (int y = q.y; y < q.y + q.span; ++y) {
    for (int x = q.x; x < q.x + q.span; ++x) {
      result = merge(result, from_id(grid.ids[y * cells + x]));
      if (result.kind == RegionKind::Invalid) { return result; }
    }
  }
  return result;
}

/* Non-owning logical read interface. Domain must be supplied by the
 * authoritative owner; never infer it from count or uniform storage. */
enum class GridDomain { Unknown, LegacyPoints, QuadCells };

/* Proposed serialized schema codes. Zero is reserved for existing
 * unversioned point storage. Unknown codes must never become writable. */
inline constexpr GridDomain decode_storage_domain(const int version)
{
  switch (version) {
    case 0: return GridDomain::LegacyPoints;
    case 1: return GridDomain::QuadCells;
    default: return GridDomain::Unknown;
  }
}

/* Expected dense payload count, or -1 for an unsupported descriptor.
 * Uniform storage is validated separately and has no dense allocation. */
inline constexpr int dense_storage_count(const int version, const int side)
{
  if (!supported_side(side)) { return -1; }
  switch (decode_storage_domain(version)) {
    case GridDomain::LegacyPoints: return side * side;
    case GridDomain::QuadCells: return (side - 1) * (side - 1);
    default: return -1;
  }
}

inline constexpr bool storage_descriptor_valid(const int version,
                                               const QuadGridView grid)
{
  const int expected = dense_storage_count(version, grid.side);
  return expected > 0 && (grid.ids ? grid.count == expected :
                                     grid.count == 0 && grid.uniform_id > 0);
}

namespace storage_schema_contract {
constexpr int ids[] = {1, 2, 1, 2};
static_assert(dense_storage_count(0, 65) == 4225);
static_assert(dense_storage_count(1, 65) == 4096);
static_assert(dense_storage_count(2, 65) == -1);
static_assert(storage_descriptor_valid(0, {3, 1, nullptr, 0}));
static_assert(storage_descriptor_valid(1, {3, 1, ids, 4}));
static_assert(!storage_descriptor_valid(0, {3, 1, ids, 4}));
static_assert(!storage_descriptor_valid(2, {3, 1, nullptr, 0}));
static_assert(!storage_descriptor_valid(1, {3, 0, nullptr, 0}));
}  // namespace storage_schema_contract

struct LogicalGridView {
  GridDomain domain = GridDomain::Unknown;
  QuadGridView storage;
};

inline constexpr RegionSummary read_region(const LogicalGridView view, const QuadFootprint q)
{
  const QuadGridView g = view.storage;
  switch (view.domain) {
    case GridDomain::LegacyPoints:
      return summarize_legacy_points(g.side, g.ids, g.count, g.uniform_id, q);
    case GridDomain::QuadCells:
      return summarize(g, q);
    default:
      return {RegionKind::Invalid, 0};
  }
}

inline constexpr RegionSummary read_live_cell(const LogicalGridView view,
                                               const int live_side,
                                               const int x,
                                               const int y)
{
  return read_region(view, footprint(live_side, view.storage.side, x, y));
}

/* T10: explicit distinction between a real categorical result and a
 * deterministic visual representative. Never use preview_id for mutation,
 * Hide, Extract or automation when the complete logical footprint is mixed.
 * The legacy preview anchor agrees with the shared v0 overlay at the same
 * live grid cell; a true quad master reads the retained cells, not points.
 * No storage conversion and no dependence on GPU triangle orientation. */
struct CellCategory {
  RegionSummary region{RegionKind::Invalid, 0};
  int preview_id = 0;
  constexpr int authoritative_id() const
  {
    return region.kind == RegionKind::Uniform ? region.id : 0;
  }
};

/* Constant-time read for the visual representative only. It validates
 * the descriptor and anchor, not every ID inside the region. Use the full
 * resolver before interpreting a footprint as one authoritative category. */
inline constexpr int cell_preview_anchor(const int storage_version,
                                         const QuadGridView grid,
                                         const int live_side,
                                         const int x,
                                         const int y)
{
  if (!storage_descriptor_valid(storage_version, grid)) { return 0; }
  const auto q = footprint(live_side, grid.side, x, y);
  if (!q.valid()) { return 0; }
  const int width = decode_storage_domain(storage_version) == GridDomain::LegacyPoints ?
                        grid.side : grid.side - 1;
  const int anchor = grid.ids ? grid.ids[q.y * width + q.x] : grid.uniform_id;
  return anchor > 0 ? anchor : 0;
}

inline constexpr CellCategory resolve_live_category(const int storage_version,
                                                     const QuadGridView grid,
                                                     const int live_side,
                                                     const int x,
                                                     const int y)
{
  if (!storage_descriptor_valid(storage_version, grid)) { return {}; }
  const auto q = footprint(live_side, grid.side, x, y);
  if (!q.valid()) { return {}; }
  const GridDomain domain = decode_storage_domain(storage_version);
  const RegionSummary region = read_region({domain, grid}, q);
  if (region.kind == RegionKind::Invalid || region.kind == RegionKind::Empty) { return {}; }
  const int anchor = cell_preview_anchor(storage_version, grid, live_side, x, y);
  if (anchor <= 0) { return {}; }
  return {region, anchor};
}

namespace categorical_resolver_contract {
constexpr int legacy_mixed[] = {2,3,2,2};
constexpr int legacy_invalid[] = {2,3,0,2};
constexpr int quad_mixed[] = {5,6,5,5};
static_assert(resolve_live_category(0,{2,0,legacy_mixed,4},2,0,0).preview_id == 2);
static_assert(resolve_live_category(0,{2,0,legacy_mixed,4},2,0,0).authoritative_id() == 0);
static_assert(resolve_live_category(0,{2,0,legacy_invalid,4},2,0,0).preview_id == 0);
static_assert(resolve_live_category(1,{3,0,quad_mixed,4},3,1,0).authoritative_id() == 6);
static_assert(resolve_live_category(1,{3,0,quad_mixed,4},2,0,0).region.kind == RegionKind::Mixed);
static_assert(resolve_live_category(2,{3,1,nullptr,0},2,0,0).preview_id == 0);
}  // namespace categorical_resolver_contract

inline constexpr RegionSummary read_base_polygon(const LogicalGridView *corners,
                                                  const int count)
{
  if (!corners || count < 3 || !supported_side(corners[0].storage.side)) {
    return {RegionKind::Invalid, 0};
  }
  const int side = corners[0].storage.side;
  RegionSummary result;
  for (int i = 0; i < count; ++i) {
    if (corners[i].storage.side != side) { return {RegionKind::Invalid, 0}; }
    result = merge(result, read_region(corners[i], {0, 0, side - 1}));
    if (result.kind == RegionKind::Invalid) { return result; }
  }
  return result;
}

namespace logical_read_contract {
constexpr LogicalGridView legacy{GridDomain::LegacyPoints, {3, 5, nullptr, 0}};
constexpr LogicalGridView quad{GridDomain::QuadCells, {3, 5, nullptr, 0}};
constexpr LogicalGridView unknown{GridDomain::Unknown, {3, 5, nullptr, 0}};
constexpr LogicalGridView polygon[] = {legacy, quad, legacy};
constexpr int dense[] = {5, 6, 5, 5};
constexpr LogicalGridView mixed{GridDomain::QuadCells, {3, 0, dense, 4}};
static_assert(read_live_cell(legacy, 2, 0, 0).id == 5);
static_assert(read_live_cell(quad, 2, 0, 0).id == 5);
static_assert(read_live_cell(unknown, 2, 0, 0).kind == RegionKind::Invalid);
static_assert(read_live_cell(mixed, 2, 0, 0).kind == RegionKind::Mixed);
static_assert(read_live_cell(mixed, 3, 1, 0).id == 6);
static_assert(read_base_polygon(polygon, 3).id == 5);
static_assert(read_base_polygon(polygon, 2).kind == RegionKind::Invalid);
}  // namespace logical_read_contract

/* Dense experimental quad writer. Preflight the complete footprint before
 * mutation; protected cells or invalid IDs refuse the entire operation.
 * The caller owns allocation, undo, synchronization and publication. */
enum class QuadWriteResult { Refused, Unchanged, Changed };

inline constexpr QuadWriteResult write_footprint(int *ids,
                                                 const int count,
                                                 const int side,
                                                 const QuadFootprint q,
                                                 const int id,
                                                 const bool *protected_cells = nullptr)
{
  if (!ids || !supported_side(side) || !q.valid() || id <= 0) {
    return QuadWriteResult::Refused;
  }
  const int cells = side - 1;
  if (count != cells * cells || q.x < 0 || q.y < 0 || q.span > cells ||
      q.x > cells - q.span || q.y > cells - q.span) {
    return QuadWriteResult::Refused;
  }
  bool changed = false;
  for (int y = q.y; y < q.y + q.span; ++y) {
    for (int x = q.x; x < q.x + q.span; ++x) {
      const int i = y * cells + x;
      if (ids[i] <= 0 || (protected_cells && protected_cells[i] && ids[i] != id)) {
        return QuadWriteResult::Refused;
      }
      changed |= ids[i] != id;
    }
  }
  if (!changed) { return QuadWriteResult::Unchanged; }
  for (int y = q.y; y < q.y + q.span; ++y) {
    for (int x = q.x; x < q.x + q.span; ++x) {
      ids[y * cells + x] = id;
    }
  }
  return QuadWriteResult::Changed;
}

/* Write a live cell into an explicitly quad-domain retained master.
 * Unknown and legacy point storage are never writable through this adapter. */
inline constexpr QuadWriteResult write_live_cell(const int version,
                                                 int *ids,
                                                 const int count,
                                                 const int master_side,
                                                 const int live_side,
                                                 const int x,
                                                 const int y,
                                                 const int id,
                                                 const bool *protected_cells = nullptr)
{
  if (decode_storage_domain(version) != GridDomain::QuadCells) {
    return QuadWriteResult::Refused;
  }
  return write_footprint(ids, count, master_side,
                         footprint(live_side, master_side, x, y), id, protected_cells);
}

/* Batch preflight for a single retained grid. All footprints must be
 * writable before any cell is changed. Dirty is reported by the result. */
inline constexpr QuadWriteResult write_live_batch(const int version,
                                                  int *ids,
                                                  const int count,
                                                  const int master_side,
                                                  const int live_side,
                                                  const QuadFootprint *cells,
                                                  const int cell_count,
                                                  const int id,
                                                  const bool *protected_cells = nullptr)
{
  if (decode_storage_domain(version) != GridDomain::QuadCells || !ids ||
      !cells || cell_count <= 0 || id <= 0 || !supported_side(master_side) ||
      count != (master_side - 1) * (master_side - 1)) {
    return QuadWriteResult::Refused;
  }
  const int width = master_side - 1;
  for (int k = 0; k < cell_count; ++k) {
    if (cells[k].span != 1) { return QuadWriteResult::Refused; }
    const auto q = footprint(live_side, master_side, cells[k].x, cells[k].y);
    if (!q.valid()) { return QuadWriteResult::Refused; }
    for (int y = q.y; y < q.y + q.span; ++y) {
      for (int x = q.x; x < q.x + q.span; ++x) {
        const int i = y * width + x;
        if (ids[i] <= 0 || (protected_cells && protected_cells[i] && ids[i] != id)) {
          return QuadWriteResult::Refused;
        }
      }
    }
  }
  bool changed = false;
  for (int k = 0; k < cell_count; ++k) {
    changed |= write_live_cell(version, ids, count, master_side, live_side,
                               cells[k].x, cells[k].y, id, protected_cells) ==
               QuadWriteResult::Changed;
  }
  return changed ? QuadWriteResult::Changed : QuadWriteResult::Unchanged;
}
/* Caller-owned staged grids: validate every grid before publication.
 * Dirty flags are written only after successful preflight. Distinct grid
 * buffers must not alias; the owner supplies stable storage and undo. */
struct QuadBatchGrid {
  int *ids;
  int count;
  int master_side;
  int live_side;
  const QuadFootprint *cells;
  int cell_count;
  const bool *protected_cells;
};
inline constexpr QuadWriteResult write_grid_batches(const int version,
                                                     const QuadBatchGrid *grids,
                                                     const int grid_count,
                                                     const int id,
                                                     bool *dirty)
{
  if (decode_storage_domain(version) != GridDomain::QuadCells ||
      !grids || !dirty || grid_count <= 0 || id <= 0) {
    return QuadWriteResult::Refused;
  }
  for (int g = 0; g < grid_count; ++g) {
    const auto &v = grids[g];
    if (!v.ids || !v.cells || v.cell_count <= 0 || !supported_side(v.master_side) ||
        v.count != (v.master_side - 1) * (v.master_side - 1)) {
      return QuadWriteResult::Refused;
    }
    for (int j = 0; j < g; ++j) {
      if (grids[j].ids == v.ids) { return QuadWriteResult::Refused; }
    }
    for (int k = 0; k < v.cell_count; ++k) {
      const auto q = footprint(v.live_side, v.master_side, v.cells[k].x, v.cells[k].y);
      if (v.cells[k].span != 1 || !q.valid()) { return QuadWriteResult::Refused; }
      for (int y = q.y; y < q.y + q.span; ++y) {
        for (int x = q.x; x < q.x + q.span; ++x) {
          const int i = y * (v.master_side - 1) + x;
          if (v.ids[i] <= 0 || (v.protected_cells && v.protected_cells[i] && v.ids[i] != id)) {
            return QuadWriteResult::Refused;
          }
        }
      }
    }
  }
  bool changed = false;
  for (int g = 0; g < grid_count; ++g) {
    const auto &v = grids[g];
    dirty[g] = write_live_batch(version, v.ids, v.count, v.master_side, v.live_side,
                                v.cells, v.cell_count, id, v.protected_cells) ==
               QuadWriteResult::Changed;
    changed |= dirty[g];
  }
  return changed ? QuadWriteResult::Changed : QuadWriteResult::Unchanged;
}
namespace multi_grid_contract {
constexpr bool reject_then_publish()
{
  int a[] = {1}, b[] = {1};
  const QuadFootprint cell[] = {{0,0,1}};
  const bool protection[] = {true};
  QuadBatchGrid grids[] = {{a,1,2,2,cell,1,nullptr},{b,1,2,2,cell,1,protection}};
  bool dirty[] = {false,false};
  if (write_grid_batches(1, grids, 2, 2, dirty) != QuadWriteResult::Refused ||
      a[0] != 1 || b[0] != 1 || dirty[0] || dirty[1]) { return false; }
  grids[1].protected_cells = nullptr;
  return write_grid_batches(1, grids, 2, 2, dirty) == QuadWriteResult::Changed &&
         a[0] == 2 && b[0] == 2 && dirty[0] && dirty[1];
}
static_assert(reject_then_publish());
}  // namespace multi_grid_contract

namespace batch_contract {
constexpr bool reject_late_protection()
{
  int ids[] = {1,1,1,1};
  const QuadFootprint cells[] = {{0,0,1},{1,1,1}};
  const bool protection[] = {false,false,false,true};
  return write_live_batch(1, ids, 4, 3, 3, cells, 2, 2, protection) ==
             QuadWriteResult::Refused &&
         ids[0] == 1 && ids[3] == 1 &&
         write_live_batch(1, ids, 4, 3, 3, cells, 2, 2) ==
             QuadWriteResult::Changed &&
         ids[0] == 2 && ids[1] == 1 && ids[2] == 1 && ids[3] == 2;
}
static_assert(reject_late_protection());
}  // namespace batch_contract

namespace live_write_contract {
constexpr bool nested_cell()
{
  int ids[16] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1};
  if (write_live_cell(0, ids, 16, 5, 3, 1, 0, 2) != QuadWriteResult::Refused ||
      write_live_cell(1, ids, 16, 5, 3, 1, 0, 2) != QuadWriteResult::Changed) {
    return false;
  }
  for (int i = 0; i < 16; ++i) {
    if (ids[i] != ((i / 4 < 2 && i % 4 >= 2) ? 2 : 1)) { return false; }
  }
  return write_live_cell(1, ids, 16, 5, 3, 1, 0, 2) == QuadWriteResult::Unchanged;
}
static_assert(nested_cell());
}  // namespace live_write_contract

namespace write_contract {
constexpr bool isolated_cell()
{
  int ids[] = {1, 1, 1, 1};
  return write_footprint(ids, 4, 3, {1, 0, 1}, 2) == QuadWriteResult::Changed &&
         ids[0] == 1 && ids[1] == 2 && ids[2] == 1 && ids[3] == 1;
}
constexpr bool atomic_refusal()
{
  int ids[] = {1, 1, 1, 1};
  const bool protection[] = {false, false, false, true};
  return write_footprint(ids, 4, 3, {0, 0, 2}, 2, protection) ==
             QuadWriteResult::Refused &&
         ids[0] == 1 && ids[1] == 1 && ids[2] == 1 && ids[3] == 1;
}
static_assert(isolated_cell());
static_assert(atomic_refusal());
}  // namespace write_contract

/* L0 logical polygon = all of its retained corner-grid quad regions.
 * Input must be the contiguous corner range of that polygon. It is read-only
 * and supports n-gons as well as quads; mixed retained data stays intact. */
inline RegionSummary summarize_base_face(const QuadGridView *corners, const int count)
{
  if (!corners || count < 3) { return {RegionKind::Invalid, 0}; }
  RegionSummary result;
  const int side = corners[0].side;
  if (!supported_side(side)) { return {RegionKind::Invalid, 0}; }
  for (int i = 0; i < count; ++i) {
    if (corners[i].side != side) { return {RegionKind::Invalid, 0}; }
    result = merge(result, summarize(corners[i], {0, 0, side - 1}));
    if (result.kind == RegionKind::Invalid) { return result; }
  }
  return result;
}

}  // namespace blender::bke::facesets_quad_v18
