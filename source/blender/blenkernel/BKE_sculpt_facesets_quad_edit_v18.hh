/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_sculpt_facesets_quad_domain_v18.hh"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace blender::bke::facesets_quad_v18 {

/* Standalone reference storage, deliberately distinct from the DNA point
 * master. Empty ids means uniform; dense arrays contain quad cells only. */
struct QuadGrid {
  int side = 0;
  int uniform_id = 0;
  std::vector<int> ids;
  QuadGridView view() const
  {
    return {side, uniform_id, ids.empty() ? nullptr : ids.data(), int(ids.size())};
  }
};

/* Explicit legacy import preview. Mixed corner IDs are reported rather
 * than silently discarded. Destination remains unchanged on refusal.
 * This is not a DNA migration: the original point master stays authoritative. */
enum class LegacyImportResult { Invalid, Mixed, Converted };

inline LegacyImportResult import_uniform_cells(const int side,
                                                const int *points,
                                                const int count,
                                                const int uniform_id,
                                                QuadGrid &out)
{
  if (!supported_side(side) ||
      (points ? count != side * side : count != 0 || uniform_id <= 0)) {
    return LegacyImportResult::Invalid;
  }
  QuadGrid pending;
  pending.side = side;
  if (!points) {
    pending.uniform_id = uniform_id;
  }
  else {
    for (int i = 0; i < count; ++i) {
      if (points[i] <= 0) { return LegacyImportResult::Invalid; }
    }
    /* Every adjacent pair of cells shares points. If all cells are
     * individually uniform, the connected grid is globally uniform.
     * Avoid allocating a dense temporary merely to compact it again. */
    const int first = points[0];
    if (!std::all_of(points, points + count, [first](int id) { return id == first; })) {
      return LegacyImportResult::Mixed;
    }
    pending.uniform_id = first;
  }
  out = std::move(pending);
  return LegacyImportResult::Converted;
}

/* Stage exact refinement without modifying the source or destination on
 * refusal. Budget covers the dense destination ID payload only. */
enum class RefineResult { Invalid, OverBudget, Unchanged, Staged };

inline RefineResult stage_refinement(const QuadGrid &source,
                                     const int new_side,
                                     const size_t budget,
                                     QuadGrid &out)
{
  if (!supported_side(source.side) || !supported_side(new_side) ||
      new_side < source.side) {
    return RefineResult::Invalid;
  }
  const RegionSummary summary = summarize(source.view(), {0, 0, source.side - 1});
  if (summary.kind == RegionKind::Invalid || summary.kind == RegionKind::Empty) {
    return RefineResult::Invalid;
  }
  if (new_side == source.side) {
    return RefineResult::Unchanged;
  }
  QuadGrid pending;
  pending.side = new_side;
  if (summary.kind == RegionKind::Uniform) {
    pending.uniform_id = summary.id;
  }
  else {
    const int cells = new_side - 1;
    const size_t count = size_t(cells) * cells;
    if (count > budget / sizeof(int)) {
      return RefineResult::OverBudget;
    }
    pending.uniform_id = source.ids.front();
    pending.ids.resize(count);
    for (int y = 0; y < cells; ++y) {
      for (int x = 0; x < cells; ++x) {
        pending.ids[y * cells + x] =
            source.ids[refinement_parent_index(source.side, new_side, x, y)];
      }
    }
  }
  out = std::move(pending);
  return RefineResult::Staged;
}

/* Whole-master staging: publish only after every grid succeeds.
 * Caller must serialize topology and edits until exchange. */
inline RefineResult stage_master_refinement(const std::vector<QuadGrid> &live,
                                            const int new_side,
                                            const size_t budget,
                                            std::vector<QuadGrid> &out)
{
  if (live.empty() || !supported_side(new_side)) {
    return RefineResult::Invalid;
  }
  const int old_side = live.front().side;
  if (!supported_side(old_side) || new_side < old_side) {
    return RefineResult::Invalid;
  }
  std::vector<QuadGrid> pending;
  pending.reserve(live.size());
  size_t remaining = budget;
  for (const QuadGrid &grid : live) {
    if (grid.side != old_side) {
      return RefineResult::Invalid;
    }
    QuadGrid replacement;
    const RefineResult result = stage_refinement(grid, new_side, remaining, replacement);
    if (result == RefineResult::Invalid || result == RefineResult::OverBudget) {
      return result;
    }
    if (result == RefineResult::Staged) {
      remaining -= replacement.ids.size() * sizeof(int);
      pending.push_back(std::move(replacement));
    }
  }
  if (new_side == old_side) {
    return RefineResult::Unchanged;
  }
  out.swap(pending);
  return RefineResult::Staged;
}

/* Stage a categorical transpose only after orientation has been proven by
 * the caller. Uniform grids need no dense allocation. */
inline RefineResult stage_transpose(const QuadGrid &source,
                                    const size_t budget,
                                    QuadGrid &out)
{
  if (!supported_side(source.side)) {
    return RefineResult::Invalid;
  }
  const RegionSummary summary = summarize(source.view(), {0, 0, source.side - 1});
  if (summary.kind == RegionKind::Invalid || summary.kind == RegionKind::Empty) {
    return RefineResult::Invalid;
  }
  QuadGrid pending;
  pending.side = source.side;
  if (summary.kind == RegionKind::Uniform) {
    pending.uniform_id = summary.id;
  }
  else {
    if (source.ids.size() > budget / sizeof(int)) {
      return RefineResult::OverBudget;
    }
    pending.uniform_id = source.ids.front();
    pending.ids.resize(source.ids.size());
    const int cells = source.side - 1;
    for (int y = 0; y < cells; ++y) {
      for (int x = 0; x < cells; ++x) {
        pending.ids[y * cells + x] = source.ids[transposed_cell_index(source.side, x, y)];
      }
    }
  }
  out = std::move(pending);
  return RefineResult::Staged;
}

struct EditRequest {
  int grid = -1;
  QuadFootprint region;
  int new_id = 0;
  /* Optional retained cell visibility, nonzero = hidden. */
  const uint8_t *hidden = nullptr;
  int hidden_count = 0;
  /* Optional retained cell mask protection, nonzero = protected.
   * Caller must derive this independently of stroke falloff. */
  const uint8_t *masked = nullptr;
  int masked_count = 0;
};

struct GridDelta {
  int grid;
  QuadGrid replacement;
};

enum class EditResult { Invalid, OverBudget, Unchanged, Staged };

/* Stage a unique request per grid. A coarse face maps to all its corner
 * grids; a live CCG quad maps to its footprint. No live writes occur during
 * staging. Caller owns topology/visibility lifetime and serialization.
 * Budget counts worst-case staged dense ID payload only, not process RAM. */
inline EditResult stage_edits(const std::vector<QuadGrid> &live,
                              const std::vector<EditRequest> &requests,
                              const size_t budget,
                              std::vector<GridDelta> &out)
{
  out.clear();
  std::vector<GridDelta> pending;
  size_t reserved = 0;
  std::vector<int> requested_grids;
  requested_grids.reserve(requests.size());
  for (const EditRequest &req : requests) {
    if (req.grid < 0 || size_t(req.grid) >= live.size() || req.new_id <= 0) {
      return EditResult::Invalid;
    }
    requested_grids.push_back(req.grid);
  }
  std::sort(requested_grids.begin(), requested_grids.end());
  if (std::adjacent_find(requested_grids.begin(), requested_grids.end()) !=
      requested_grids.end()) {
    return EditResult::Invalid;
  }
  for (const EditRequest &req : requests) {
    const QuadGrid &source = live[req.grid];
    if (!supported_side(source.side)) { return EditResult::Invalid; }
    const int cells = source.side - 1;
    const int count = cells * cells;
    if (summarize(source.view(), {0, 0, cells}).kind == RegionKind::Invalid ||
        summarize(source.view(), req.region).kind == RegionKind::Invalid ||
        (req.hidden ? req.hidden_count != count : req.hidden_count != 0) ||
        (req.masked ? req.masked_count != count : req.masked_count != 0)) {
      return EditResult::Invalid;
    }
    const auto &q = req.region;
    const auto writable = [&](const int i) {
      return (!req.hidden || !req.hidden[i]) && (!req.masked || !req.masked[i]);
    };
    bool changed = false;
    for (int y = q.y; y < q.y + q.span; ++y) {
      for (int x = q.x; x < q.x + q.span; ++x) {
        const int i = y * cells + x;
        const int old_id = source.ids.empty() ? source.uniform_id : source.ids[i];
        changed |= writable(i) && old_id != req.new_id;
      }
    }
    if (!changed) { continue; }
    const size_t bytes = size_t(count) * sizeof(int);
    if (bytes > budget - reserved) { return EditResult::OverBudget; }
    reserved += bytes;
    QuadGrid dst = source;
    if (dst.ids.empty()) { dst.ids.assign(count, dst.uniform_id); }
    for (int y = q.y; y < q.y + q.span; ++y) {
      for (int x = q.x; x < q.x + q.span; ++x) {
        const int i = y * cells + x;
        if (writable(i)) { dst.ids[i] = req.new_id; }
      }
    }
    const int first = dst.ids.front();
    if (std::all_of(dst.ids.begin(), dst.ids.end(), [&](int id) { return id == first; })) {
      dst.uniform_id = first;
      std::vector<int>().swap(dst.ids);
    }
    pending.push_back({req.grid, std::move(dst)});
  }
  out.swap(pending);
  return out.empty() ? EditResult::Unchanged : EditResult::Staged;
}

/* Exchange staged descriptors for commit, then repeat for undo/redo.
 * Reference only: caller must guarantee same topology and exclusive access
 * since staging. No allocation during exchange. */
inline void exchange_edits(std::vector<QuadGrid> &live, std::vector<GridDelta> &delta)
{
  for (GridDelta &entry : delta) {
    std::swap(live[entry.grid], entry.replacement);
  }
}

/* Checked sparse exchange for reference undo/redo. Binding tokens must
 * identify the same ordered corner topology, not merely the same count.
 * Preflight every entry before swapping any payload. */
inline bool exchange_edits_checked(std::vector<QuadGrid> &live,
                                   std::vector<GridDelta> &delta,
                                   const uint64_t live_binding,
                                   const uint64_t snapshot_binding,
                                   const size_t budget)
{
  if (live_binding == 0 || live_binding != snapshot_binding) {
    return false;
  }
  std::vector<int> seen;
  seen.reserve(delta.size());
  size_t remaining = budget;
  for (const GridDelta &entry : delta) {
    if (entry.grid < 0 || size_t(entry.grid) >= live.size()) {
      return false;
    }
    const QuadGrid &current = live[entry.grid];
    const QuadGrid &saved = entry.replacement;
    if (!supported_side(current.side) || current.side != saved.side ||
        summarize(current.view(), {0, 0, current.side - 1}).kind == RegionKind::Invalid ||
        summarize(saved.view(), {0, 0, saved.side - 1}).kind == RegionKind::Invalid) {
      return false;
    }
    if (current.ids.capacity() > remaining / sizeof(int)) {
      return false;
    }
    remaining -= current.ids.capacity() * sizeof(int);
    seen.push_back(entry.grid);
  }
  std::sort(seen.begin(), seen.end());
  if (std::adjacent_find(seen.begin(), seen.end()) != seen.end()) {
    return false;
  }
  exchange_edits(live, delta);
  return true;
}

/* Exact ordered binding comparison avoids hash collisions and rejects
 * reordered topology even when the number of corners is unchanged.
 * The native owner must capture these IDs before the first edit. */
inline bool ordered_binding_matches(const std::vector<int> &live_ids,
                                    const std::vector<int> &saved_ids,
                                    const size_t grid_count)
{
  if (grid_count == 0 || live_ids.size() != grid_count || saved_ids != live_ids) {
    return false;
  }
  std::vector<int> sorted = live_ids;
  std::sort(sorted.begin(), sorted.end());
  return sorted.front() > 0 &&
         std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end();
}

inline bool exchange_edits_bound(std::vector<QuadGrid> &live,
                                 std::vector<GridDelta> &delta,
                                 const std::vector<int> &live_ids,
                                 const std::vector<int> &saved_ids,
                                 const size_t budget)
{
  if (!ordered_binding_matches(live_ids, saved_ids, live.size())) {
    return false;
  }
  return exchange_edits_checked(live, delta, 1, 1, budget);
}

/* Dense-to-dense undo stores changed cells only. Uniform transitions remain
 * on GridDelta, since they change allocation ownership. The owner must use
 * one representation per grid and serialize capture/publication/exchange. */
struct SparseCellDelta {
  int grid;
  int cell;
  int side;
  int saved_id;
};
inline bool stage_sparse_cell_undo(const std::vector<QuadGrid> &live,
                                  const std::vector<GridDelta> &staged,
                                  const size_t budget,
                                  std::vector<SparseCellDelta> &out)
{
  std::vector<SparseCellDelta> pending;
  std::vector<int> seen;
  seen.reserve(staged.size());
  for (const GridDelta &entry : staged) {
    if (entry.grid < 0 || size_t(entry.grid) >= live.size()) { return false; }
    seen.push_back(entry.grid);
  }
  std::sort(seen.begin(), seen.end());
  if (std::adjacent_find(seen.begin(), seen.end()) != seen.end()) { return false; }
  for (const GridDelta &entry : staged) {
    const auto &a = live[entry.grid];
    const auto &b = entry.replacement;
    if (!supported_side(a.side) || a.side != b.side || a.ids.empty() || b.ids.empty() ||
        !storage_descriptor_valid(1, a.view()) || !storage_descriptor_valid(1, b.view())) {
      return false;
    }
    for (size_t i = 0; i < a.ids.size(); ++i) {
      if (a.ids[i] <= 0 || b.ids[i] <= 0) { return false; }
      if (a.ids[i] != b.ids[i]) {
        if (pending.size() >= budget / sizeof(SparseCellDelta)) { return false; }
        pending.push_back({entry.grid, int(i), a.side, a.ids[i]});
      }
    }
  }
  std::sort(pending.begin(), pending.end(), [](const auto &a, const auto &b) {
    return a.grid < b.grid || (a.grid == b.grid && a.cell < b.cell);
  });
  out.swap(pending);
  return true;
}

/* Validate all addresses and ordering before swapping a single category.
 * The ordered binding must be captured before the first write. */
inline bool exchange_sparse_cells_bound(std::vector<QuadGrid> &live,
                                        std::vector<SparseCellDelta> &delta,
                                        const std::vector<int> &live_ids,
                                        const std::vector<int> &saved_ids)
{
  if (!ordered_binding_matches(live_ids, saved_ids, live.size())) { return false; }
  int previous_grid = -1, previous_cell = -1;
  for (const auto &d : delta) {
    if (d.grid < 0 || size_t(d.grid) >= live.size() || d.saved_id <= 0 ||
        d.grid < previous_grid || (d.grid == previous_grid && d.cell <= previous_cell)) {
      return false;
    }
    const auto &g = live[d.grid];
    if (g.side != d.side || !storage_descriptor_valid(1, g.view()) ||
        d.cell < 0 || size_t(d.cell) >= g.ids.size() || g.ids[d.cell] <= 0) {
      return false;
    }
    previous_grid = d.grid;
    previous_cell = d.cell;
  }
  for (auto &d : delta) { std::swap(live[d.grid].ids[d.cell], d.saved_id); }
  return true;
}

}  // namespace blender::bke::facesets_quad_v18
