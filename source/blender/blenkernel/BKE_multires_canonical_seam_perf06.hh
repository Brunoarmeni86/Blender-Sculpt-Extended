/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>

/* Diagnostic position-only dependency replay. A stage is a set of disjoint
 * native writes; input order within a group is significant. No live stores. */
namespace blender::bke::multires_canonical_seam {
using Slot = uint64_t;
using Position = std::array<float, 3>;
enum class Kind { Pair, Accumulate };
struct Group {
  Kind kind;
  std::vector<Slot> slots;
};

class Plan {
  static constexpr std::size_t max_slots = 65536;
  static constexpr std::size_t max_visits = 2000000;
  static constexpr std::size_t max_members = 64;
  Slot extent_;
  std::size_t visits_ = 0;
  std::unordered_set<Slot> needed_;
  std::vector<std::vector<Group>> reverse_;
  bool valid_ = true;

 public:
  explicit Plan(Slot extent) : extent_(extent) {}
  bool target(Slot slot)
  {
    if (!valid_ || !reverse_.empty() || slot >= extent_) {
      return valid_ = false;
    }
    if (!needed_.insert(slot).second) {
      return valid_ = false;
    }
    return valid_ = needed_.size() <= max_slots;
  }

  /* Enumerate every group in this stage. Reject overlaps even in unrelated
   * groups: native parallel stage order is only defined for disjoint writes.
   * Snapshot needed_ until the stage ends; then expand its raw dependencies. */
  template<typename Enumerate> bool reverse_stage(Enumerate enumerate)
  {
    if (!valid_ || reverse_.size() >= 6 || needed_.empty()) {
      return valid_ = false;
    }
    std::unordered_set<Slot> seen;
    std::unordered_set<Slot> next = needed_;
    std::vector<Group> groups;
    const auto add = [&](Kind kind, const std::vector<Slot> &slots) {
      if (!valid_ || slots.empty() || slots.size() > max_members ||
          (kind == Kind::Pair && slots.size() != 2) ||
          slots.size() > max_visits - visits_) {
        return valid_ = false;
      }
      visits_ += slots.size();
      bool hit = false;
      for (Slot slot : slots) {
        if (slot >= extent_ || !seen.insert(slot).second) {
          return valid_ = false;
        }
        hit |= needed_.count(slot) != 0;
      }
      if (hit) {
        next.insert(slots.begin(), slots.end());
        if (next.size() > max_slots) {
          return valid_ = false;
        }
        groups.push_back({kind, slots});
      }
      return true;
    };
    if (!enumerate(add) || !valid_) {
      return valid_ = false;
    }
    needed_ = std::move(next);
    reverse_.push_back(std::move(groups));
    return true;
  }

  /* Query the native group containing each needed slot, rather than scan
   * all groups of the topology. Lookup must return ordered full membership
   * (empty means identity). Validate every reached member's reverse mapping. */
  template<typename Lookup> bool reverse_stage_local(int stage, Lookup lookup)
  {
    return reverse_stage([&](const auto &add) {
      std::unordered_set<Slot> done;
      for (Slot slot : needed_) {
        if (done.count(slot)) {
          continue;
        }
        Group group{Kind::Accumulate, {}};
        if (!lookup(stage, slot, group)) {
          return false;
        }
        if (group.slots.empty()) {
          done.insert(slot);
          continue;
        }
        if (group.slots.size() > max_members ||
            std::find(group.slots.begin(), group.slots.end(), slot) == group.slots.end()) {
          return false;
        }
        for (Slot member : group.slots) {
          Group reverse{Kind::Accumulate, {}};
          if (!done.insert(member).second || !lookup(stage, member, reverse) ||
              reverse.kind != group.kind || reverse.slots != group.slots) {
            return false;
          }
        }
        if (!add(group.kind, group.slots)) {
          return false;
        }
      }
      return true;
    });
  }

  /* Conservative forward closure of a set of raw changed slots. Every
   * reached group may change all of its outputs. Identity slots survive.
   * This proves only reachability in the supplied schedule, not completeness
   * of the input writer footprint or canonical baseline. */
  template<typename Lookup>
  static bool forward_closure(Slot extent, std::unordered_set<Slot> &slots, Lookup lookup)
  {
    if (slots.empty() || slots.size() > max_slots) {
      return false;
    }
    for (Slot slot : slots) {
      if (slot >= extent) return false;
    }
    std::size_t visits = 0;
    for (int stage = 0; stage < 6; ++stage) {
      auto next = slots;
      std::unordered_set<Slot> done;
      for (Slot slot : slots) {
        if (done.count(slot)) continue;
        Group group{Kind::Accumulate, {}};
        if (!lookup(stage, slot, group)) return false;
        if (group.slots.empty()) {
          done.insert(slot);
          continue;
        }
        if (group.slots.size() > max_members ||
            (group.kind == Kind::Pair && group.slots.size() != 2) ||
            group.slots.size() > max_visits - visits ||
            std::find(group.slots.begin(), group.slots.end(), slot) == group.slots.end()) {
          return false;
        }
        visits += group.slots.size();
        for (Slot member : group.slots) {
          Group reverse{Kind::Accumulate, {}};
          if (member >= extent || !done.insert(member).second ||
              !lookup(stage, member, reverse) || reverse.kind != group.kind ||
              reverse.slots != group.slots) {
            return false;
          }
          next.insert(member);
          if (next.size() > max_slots) return false;
        }
      }
      slots = std::move(next);
    }
    return true;
  }

  /* Independent full-stage enumeration for small diagnostic fixtures.
   * Keep it separate from lookup-based traversal. */
  template<typename Enumerate>
  static bool forward_closure_global(Slot extent, std::unordered_set<Slot> &slots,
                                     Enumerate enumerate)
  {
    if (slots.empty() || slots.size() > max_slots) return false;
    for (Slot slot : slots) if (slot >= extent) return false;
    std::size_t visits = 0;
    for (int stage = 0; stage < 6; ++stage) {
      auto next = slots;
      std::unordered_set<Slot> seen;
      bool valid = true;
      const auto add = [&](Kind kind, const std::vector<Slot> &members) {
        if (!valid || members.empty() || members.size() > max_members ||
            (kind == Kind::Pair && members.size() != 2) ||
            members.size() > max_visits - visits) return valid = false;
        visits += members.size();
        bool hit = false;
        for (Slot slot : members) {
          if (slot >= extent || !seen.insert(slot).second) return valid = false;
          hit |= slots.count(slot) != 0;
        }
        if (hit) {
          next.insert(members.begin(), members.end());
          if (next.size() > max_slots) return valid = false;
        }
        return true;
      };
      if (!enumerate(stage, add) || !valid) return false;
      slots = std::move(next);
    }
    return true;
  }

  std::size_t raw_slots() const { return needed_.size(); }
  std::size_t visits() const { return visits_; }

  /* Only a complete six-stage reverse plan exposes its raw dependencies.
   * Sorted output is deterministic and does not grant write authority. */
  bool raw_members(std::vector<Slot> &members) const
  {
    if (!valid_ || reverse_.size() != 6) return false;
    members.assign(needed_.begin(),needed_.end());
    std::sort(members.begin(),members.end());
    return true;
  }

  template<typename Query, typename Consume> bool replay(Query query, Consume consume) const
  {
    return replay_stages(query, consume, [](int, const auto &) {});
  }

  /* Stage zero is the raw input. Stages one to six follow native forward order. */
  template<typename Query, typename Consume, typename Observe>
  bool replay_stages(Query query, Consume consume, Observe observe) const
  {
    if (!valid_ || reverse_.size() != 6) {
      return false;
    }
    std::unordered_map<Slot, Position> values;
    values.reserve(needed_.size());
    for (Slot slot : needed_) {
      Position p{};
      if (!query(slot, p)) {
        return false;
      }
      for (float v : p) {
        if (!std::isfinite(v)) {
          return false;
        }
      }
      values.emplace(slot, p);
    }
    int step = 0;
    observe(step, std::as_const(values));
    for (auto stage = reverse_.rbegin(); stage != reverse_.rend(); ++stage) {
      for (const Group &group : *stage) {
        Position p{};
        if (group.kind == Kind::Pair) {
          const Position &a = values.at(group.slots[0]);
          const Position &b = values.at(group.slots[1]);
          for (int axis = 0; axis < 3; ++axis) {
            p[axis] = (a[axis] + b[axis]) * 0.5f;
          }
        }
        else {
          for (Slot slot : group.slots) {
            const Position &v = values.at(slot);
            for (int axis = 0; axis < 3; ++axis) {
              p[axis] += v[axis];
            }
          }
          const float inv = 1.0f / float(group.slots.size());
          for (float &v : p) {
            v *= inv;
          }
        }
        for (float v : p) {
          if (!std::isfinite(v)) {
            return false;
          }
        }
        for (Slot slot : group.slots) {
          values.at(slot) = p;
        }
      }
      observe(++step, std::as_const(values));
    }
    return consume(values);
  }
};
}  // namespace blender::bke::multires_canonical_seam
