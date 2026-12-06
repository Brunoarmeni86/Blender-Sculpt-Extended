/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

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

  std::size_t raw_slots() const { return needed_.size(); }
  std::size_t visits() const { return visits_; }

  template<typename Query, typename Consume> bool replay(Query query, Consume consume) const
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
    }
    return consume(values);
  }
};
}  // namespace blender::bke::multires_canonical_seam
