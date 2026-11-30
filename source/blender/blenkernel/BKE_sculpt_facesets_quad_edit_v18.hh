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
    const int cells = side - 1;
    pending.ids.reserve(cells * cells);
    for (int y = 0; y < cells; ++y) {
      for (int x = 0; x < cells; ++x) {
        const int i = y * side + x;
        const int id = points[i];
        if (points[i + 1] != id || points[i + side] != id ||
            points[i + side + 1] != id) {
          return LegacyImportResult::Mixed;
        }
        pending.ids.push_back(id);
      }
    }
    pending.uniform_id = pending.ids.front();
    if (std::all_of(pending.ids.begin(), pending.ids.end(),
                    [&](int id) { return id == pending.uniform_id; })) {
      std::vector<int>().swap(pending.ids);
    }
  }
  out = std::move(pending);
  return LegacyImportResult::Converted;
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

}  // namespace blender::bke::facesets_quad_v18
