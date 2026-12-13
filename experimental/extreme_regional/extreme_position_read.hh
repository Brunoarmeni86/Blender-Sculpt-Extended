/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_canonical_seam_perf06.hh"
#include <memory>
#include <new>
#include <limits>

namespace blender::bke::extreme_research {
using namespace multires_canonical_seam;

/* Detached read adapter. Caller must hold a real, coherent evaluator/topology
 * read interval for prepare/read. Identity checks alone do not provide a lease.
 * The raw callback must reproduce the native full-position evaluator, including
 * all active layer and residual composition, before the six native seam stages. */
struct Layout {
  uint64_t owner, view, topology, layout, seam_policy, extent;
  bool operator==(const Layout &) const = default;
};
struct Revision {
  Layout layout;
  uint64_t geometry, displacement, layers, evaluator;
  bool operator==(const Revision &) const = default;
};
struct Result {
  Revision revision{};
  std::vector<Position> positions;
};

class PositionRegion {
  Layout layout_;
  std::vector<Slot> targets_;
  Plan plan_;
  PositionRegion(Layout layout) : layout_(layout), plan_(layout.extent) {}
 public:
  PositionRegion(const PositionRegion &) = delete;
  PositionRegion &operator=(const PositionRegion &) = delete;
  size_t raw_count() const { return plan_.raw_slots(); }
  size_t target_count() const { return targets_.size(); }

  template<class Lookup>
  static std::unique_ptr<PositionRegion> prepare(Layout layout,
      const std::vector<Slot> &targets, size_t raw_cap, Lookup lookup)
  {
    if (!layout.owner || !layout.view || !layout.topology || !layout.layout ||
        !layout.seam_policy || !layout.extent || targets.empty() ||
        targets.size() > raw_cap || raw_cap > 65536 ||
        !std::is_sorted(targets.begin(), targets.end()) ||
        std::adjacent_find(targets.begin(), targets.end()) != targets.end()) return {};
    try {
      auto p = std::unique_ptr<PositionRegion>(new PositionRegion(layout));
      p->targets_ = targets;
      for (Slot s : targets) if (!p->plan_.target(s)) return {};
      for (int stage = 5; stage >= 0; --stage) {
        if (!p->plan_.reverse_stage_local(stage, lookup) || p->raw_count() > raw_cap) return {};
      }
      return p;
    }
    catch (const std::bad_alloc &) { return {}; }
  }

  /* payload_budget covers old output capacity + candidate output + raw position
   * values, NOT hash metadata, group storage, evaluator scratch or allocator
   * overhead. Plan has independent fixed member/visit caps. No GPU or master. */
  template<class Current, class Raw>
  bool read(Revision requested, uint64_t payload_budget, Current current,
            Raw raw, Result &out) const
  {
    if (!(requested.layout == layout_) || !(current() == requested) ||
        !requested.geometry || !requested.displacement || !requested.layers || !requested.evaluator) return false;
    const uint64_t max_positions = payload_budget / sizeof(Position);
    if (out.positions.capacity() > max_positions) return false;
    uint64_t left = max_positions - out.positions.capacity();
    if (raw_count() > left || target_count() > left - raw_count()) return false;
    try {
      Result next;
      next.revision = requested;
      next.positions.reserve(target_count());
      if (next.positions.capacity() > left - raw_count()) return false;
      bool ok = plan_.replay(raw, [&](const auto &values) {
        for (Slot s : targets_) {
          auto i = values.find(s);
          if (i == values.end()) return false;
          next.positions.push_back(i->second);
        }
        return true;
      });
      if (!ok || !(current() == requested)) return false;
      out.positions.swap(next.positions);
      out.revision = requested;
      return true;
    }
    catch (const std::bad_alloc &) { return false; }
  }
};
} // namespace blender::bke::extreme_research
