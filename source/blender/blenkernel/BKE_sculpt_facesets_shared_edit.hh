/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_sculpt_facesets_quad_domain_v18.hh"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace blender::bke::facesets_shared {

/* Portable categorical contract. Native DNA, PBVH, GPU, RNA and allocation
 * ownership are adapters. A point owns its nearest coarse point (legacy);
 * a cell owns its half-open dyadic parent. Never interpolate category IDs. */
inline constexpr int nearest_point_owner(int x, int y, int side, int stride)
{
  return std::min((y + stride / 2) / stride, side - 1) * side +
         std::min((x + stride / 2) / stride, side - 1);
}
/* Inverse of nearest_point_owner on one axis. Half-open intervals
 * partition the fine lattice without gaps or overlaps. Midpoint ties
 * belong to the higher owner, including at the clamped last sample. */
struct PointOwnerRange {
  int begin, end;
};
inline constexpr PointOwnerRange point_owner_range(int owner,int live_side,int stride)
{
  if (live_side<2 || live_side>4097 || stride<1 || stride>4096 ||
      owner<0 || owner>=live_side || (live_side-1)*stride>4096)
    return {0,0};
  const int fine=(live_side-1)*stride+1;
  return {owner==0?0:owner*stride-stride/2,
          owner==live_side-1?fine:(owner+1)*stride-stride/2};
}

inline constexpr int replace_matching(int fine, int source, int target)
{
  return fine == source ? target : fine;
}
inline constexpr int live_owner(int version, int retained_side, int live_side, int x, int y)
{
  using namespace facesets_quad_v18;
  if (!supported_side(retained_side) || !supported_side(live_side) ||
      live_side > retained_side || decode_storage_domain(version) == GridDomain::Unknown) {
    return -1;
  }
  const int width = retained_side - version;
  if (x < 0 || y < 0 || x >= width || y >= width) { return -1; }
  const int stride = (retained_side - 1) / (live_side - 1);
  return version == 0 ? nearest_point_owner(x, y, live_side, stride) :
                        (y / stride) * (live_side - 1) + x / stride;
}

/* target=0 is no-op; source=0 means explicit paint/gesture overwrite.
 * Boundary edits supply source>0: unrelated retained IDs are immutable.
 * The caller resolves actual selection, not the overlay representative. */
struct Command {
  int source = 0;
  int target = 0;
};
inline constexpr bool valid(Command c)
{
  return c.source >= 0 && c.target >= 0 && (c.target > 0 || c.source == 0);
}
inline constexpr int apply(int fine, Command c)
{
  return c.target == 0 ? fine :
         c.source == 0 ? c.target : replace_matching(fine, c.source, c.target);
}

/* Version-aware standalone storage for staging and tests, NOT Blender DNA.
 * Empty dense payload means uniform. Do not mix schemas in one master. */
struct Grid {
  int version = 0, side = 0, uniform_id = 0;
  std::vector<int> ids;
  facesets_quad_v18::QuadGridView view() const
  {
    return {side, uniform_id, ids.empty() ? nullptr : ids.data(), int(ids.size())};
  }
};
inline bool valid_grid(const Grid &g)
{
  using namespace facesets_quad_v18;
  return storage_descriptor_valid(g.version, g.view()) &&
         std::all_of(g.ids.begin(), g.ids.end(), [](int id) { return id > 0; });
}
inline int value_at(const Grid &g, int i)
{
  return g.ids.empty() ? g.uniform_id : g.ids[i];
}

enum class Protection { Skip, Refuse };
enum class Result { Invalid, Protected, OverBudget, Unchanged, Staged };
struct Request {
  int grid = -1, live_side = 0;
  const Command *commands = nullptr;
  int command_count = 0;
  const uint8_t *protected_sites = nullptr;
  int protection_count = 0;
  Protection protection = Protection::Skip;
};
struct Delta {
  int grid = -1;
  Grid replacement;
  size_t changed_sites = 0;
};

/* Staging reads exactly one immutable grid. The dense payload budget is
 * conservative even if the result compacts to uniform. No output is
 * modified on refusal, including allocation failure propagated to caller.
 * A fine site's protection is independent from live falloff. */
inline Result stage_grid(const Grid &source, const Request &req,
                         size_t budget, Delta &out)
{
  using namespace facesets_quad_v18;
  if (!valid_grid(source) || req.grid < 0 || !req.commands ||
      req.live_side > source.side ||
      req.command_count != dense_storage_count(source.version, req.live_side) ||
      (req.protection != Protection::Skip && req.protection != Protection::Refuse)) {
    return Result::Invalid;
  }
  const int count = dense_storage_count(source.version, source.side);
  if (count <= 0 || req.command_count <= 0 ||
      (req.protected_sites ? req.protection_count != count : req.protection_count != 0)) {
    return Result::Invalid;
  }
  for (int i = 0; i < req.command_count; ++i) {
    if (!valid(req.commands[i])) { return Result::Invalid; }
  }
  const int width = source.side - source.version;
  const auto desired = [&](int i) {
    const int owner = live_owner(source.version, source.side, req.live_side,
                                 i % width, i / width);
    return apply(value_at(source, i), req.commands[owner]);
  };
  size_t changed = 0;
  for (int i = 0; i < count; ++i) {
    if (desired(i) == value_at(source, i)) { continue; }
    if (req.protected_sites && req.protected_sites[i]) {
      if (req.protection == Protection::Refuse) { return Result::Protected; }
      continue;
    }
    ++changed;
  }
  if (!changed) { return Result::Unchanged; }
  if (size_t(count) > budget / sizeof(int)) { return Result::OverBudget; }
  Delta pending;
  pending.grid = req.grid;
  pending.changed_sites = changed;
  pending.replacement.version = source.version;
  pending.replacement.side = source.side;
  pending.replacement.ids.resize(count);
  for (int i = 0; i < count; ++i) {
    pending.replacement.ids[i] = req.protected_sites && req.protected_sites[i] ?
                                   value_at(source, i) : desired(i);
  }
  const int first = pending.replacement.ids.front();
  pending.replacement.uniform_id = first;
  if (std::all_of(pending.replacement.ids.begin(), pending.replacement.ids.end(),
                  [first](int id) { return id == first; })) {
    std::vector<int>().swap(pending.replacement.ids);
  }
  out = std::move(pending);
  return Result::Staged;
}

/* Stable identity is ordered corner identity, not current grid address or
 * count. The owner must serialize changes and update its revision on all
 * topology, category and protection edits. Revision zero is invalid. */
inline bool valid_binding(const std::vector<int> &ids, size_t count)
{
  if (count == 0 || ids.size() != count) { return false; }
  auto sorted = ids;
  std::sort(sorted.begin(), sorted.end());
  return sorted.front() > 0 &&
         std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end();
}
struct Transaction {
  std::vector<int> binding;
  uint64_t expected_revision = 0;
  std::vector<Delta> deltas;
};
inline Result stage_transaction(const std::vector<Grid> &live,
                                const std::vector<int> &binding,
                                uint64_t revision,
                                const std::vector<Request> &requests,
                                size_t budget,
                                Transaction &out)
{
  if (!revision || !valid_binding(binding, live.size())) { return Result::Invalid; }
  const int version = live.front().version, side = live.front().side;
  for (const Grid &g : live) {
    if (g.version != version || g.side != side || !valid_grid(g)) { return Result::Invalid; }
  }
  std::vector<int> order;
  order.reserve(requests.size());
  for (const Request &req : requests) {
    if (req.grid < 0 || size_t(req.grid) >= live.size()) { return Result::Invalid; }
    order.push_back(req.grid);
  }
  std::sort(order.begin(), order.end());
  if (std::adjacent_find(order.begin(), order.end()) != order.end()) { return Result::Invalid; }
  Transaction pending;
  pending.binding = binding;
  pending.expected_revision = revision;
  size_t remaining = budget;
  for (const Request &req : requests) {
    Delta delta;
    const Result result = stage_grid(live[req.grid], req, remaining, delta);
    if (result == Result::Unchanged) { continue; }
    if (result != Result::Staged) { return result; }
    const size_t bytes = size_t(facesets_quad_v18::dense_storage_count(version, side)) * sizeof(int);
    remaining -= bytes;
    pending.deltas.push_back(std::move(delta));
  }
  if (pending.deltas.empty()) { return Result::Unchanged; }
  std::sort(pending.deltas.begin(), pending.deltas.end(),
            [](const Delta &a, const Delta &b) { return a.grid < b.grid; });
  out = std::move(pending);
  return Result::Staged;
}

/* Exchange requires the same ordered topology and exact owner revision.
 * Preflight every delta before the first swap; no allocation during swaps.
 * The new revision is supplied by the serialized owner. Reference direct
 * Undo/Redo only: the native undo stack must supply a separate lifecycle
 * contract for intervening operations; do not install this as native Undo. */
inline bool exchange_transaction(std::vector<Grid> &live,
                                 const std::vector<int> &binding,
                                 uint64_t &revision,
                                 Transaction &tx)
{
  if (!revision || revision == UINT64_MAX || revision != tx.expected_revision ||
      binding != tx.binding || !valid_binding(binding, live.size()) ||
      tx.deltas.empty()) { return false; }
  int previous = -1;
  for (const Delta &d : tx.deltas) {
    if (d.grid <= previous || d.grid < 0 || size_t(d.grid) >= live.size()) { return false; }
    const Grid &current = live[d.grid];
    if (current.version != d.replacement.version || current.side != d.replacement.side ||
        !valid_grid(current) || !valid_grid(d.replacement)) { return false; }
    previous = d.grid;
  }
  for (Delta &d : tx.deltas) { std::swap(live[d.grid], d.replacement); }
  tx.expected_revision = ++revision;
  return true;
}

static_assert(live_owner(0, 5, 3, 1, 1) == 4);
static_assert(live_owner(1, 5, 3, 1, 1) == 0);
static_assert(live_owner(1, 5, 3, 2, 2) == 3);
static_assert(live_owner(0, 5, 3, 4, 4) == 8);
static_assert(live_owner(2, 5, 3, 0, 0) == -1);
static_assert(apply(3,{2,5}) == 3);
static_assert(apply(2,{2,5}) == 5);
static_assert(apply(3,{0,5}) == 5);
}  // namespace blender::bke::facesets_shared
