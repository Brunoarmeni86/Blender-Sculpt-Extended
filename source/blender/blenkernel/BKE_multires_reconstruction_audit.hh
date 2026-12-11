/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <functional>
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

/* Independent aggregation of reconstructed object-space positions.
 * Distances are not acceptance tolerances. No geometry writes. */
namespace blender::bke::multires_reconstruction_audit {

/* Payload-only budget for detached A/B: hybrid positions retained while
 * the second CCG has positions + normals, plus staged/copy payload. */
inline bool rebuild_payload_fits(const uint64_t samples,
                                 const uint64_t selected_samples,
                                 const uint64_t bytes_per_point,
                                 const uint64_t budget = uint64_t(1024) * 1024 * 1024)
{
  if (!samples || !selected_samples || selected_samples > samples ||
      !bytes_per_point || bytes_per_point > budget / 3)
  {
    return false;
  }
  const uint64_t point_budget = budget / bytes_per_point;
  return samples <= point_budget / 3 &&
         selected_samples <= (point_budget - samples * 3) / 2;
}

struct Metrics {
  uint64_t samples = 0, bit_changed = 0, nonfinite = 0;
  double squared_sum = 0.0, squared_max = 0.0;

  template<typename A, typename B> void add(const A &target, const B &reconstructed)
  {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    ++samples;
    bool changed = false, finite = true;
    double squared = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
      const float x = target[axis], y = reconstructed[axis];
      changed |= std::memcmp(&x, &y, sizeof(float)) != 0;
      if (!std::isfinite(x) || !std::isfinite(y)) {
        finite = false;
      }
      else {
        const double delta = double(y) - double(x);
        squared += delta * delta;
      }
    }
    bit_changed += changed;
    if (!finite) {
      ++nonfinite;
      return;
    }
    squared_sum += squared;
    if (squared > squared_max) {
      squared_max = squared;
    }
  }

  bool comparable() const { return samples > 0 && nonfinite == 0; }
  double maximum() const
  {
    return comparable() ? std::sqrt(squared_max) : std::numeric_limits<double>::quiet_NaN();
  }
  double rms() const
  {
    return comparable() ? std::sqrt(squared_sum / double(samples)) :
                          std::numeric_limits<double>::quiet_NaN();
  }
};

/* S03: repair may only restore protected slots that were unchanged before
 * publication. At every other slot the independently reconstructed original
 * fallback must remain bit-identical. No tolerance or aggregate cancellation. */
template<typename A, typename B>
bool finite_exact(const A &a, const B &b)
{
  Metrics m;
  m.add(a, b);
  return m.comparable() && m.bit_changed == 0;
}
template<typename Value>
bool protected_repair_slot_valid(const Value &old, const Value &live,
                                 const Value &baseline, const Value &repaired,
                                 bool protected_slot)
{
  if (protected_slot) {
    return finite_exact(old, live) && finite_exact(old, repaired);
  }
  return finite_exact(baseline, repaired);
}

/* FIX01: scratch repair must never mutate a shared or borrowed page.
 * Check actual allocation identities; no ordering assumptions about pointers.
 * The caller validates allocation extents and supplies all live directories.
 * This is not a general allocator/lifetime proof. */
inline bool protected_repair_pages_disjoint(std::vector<const void *> writable,
                                            std::vector<const void *> borrowed)
{
  const std::less<const void *> less;
  std::sort(writable.begin(), writable.end(), less);
  std::sort(borrowed.begin(), borrowed.end(), less);
  return !writable.empty() &&
         std::find(writable.begin(), writable.end(), nullptr) == writable.end() &&
         std::adjacent_find(writable.begin(), writable.end()) == writable.end() &&
         std::none_of(writable.begin(), writable.end(), [&](const void *page) {
           return std::binary_search(borrowed.begin(), borrowed.end(), page, less);
         });
}

/* S02e: iteration acceptance is per slot, not a net aggregate score.
 * Exact bits outrank distance; an equal-distance different float encoding
 * is not a strict improvement. Excluded slots must remain bit-identical. */
enum class ResidualProgress : uint8_t { Same, Improved, Rejected };
template<typename Value>
ResidualProgress residual_progress(const Value &target, const Value &before,
                                   const Value &after, bool selected)
{
  Metrics a, b;
  a.add(target,before);
  b.add(target,after);
  if (!a.comparable() || !b.comparable()) return ResidualProgress::Rejected;
  if (finite_exact(before,after)) return ResidualProgress::Same;
  if (!selected || !a.bit_changed) return ResidualProgress::Rejected;
  if (!b.bit_changed || b.squared_sum < a.squared_sum) return ResidualProgress::Improved;
  return ResidualProgress::Rejected;
}

/* B3: three exact comparisons of the same protected slot. A transition
 * describes observed state, not permission to preserve or write a payload. */
enum class ProtectionTransition : uint8_t {
  Unchanged, BeforePublication, PublicationOnly, Restored, AllDistinct, Invalid, Count
};
inline ProtectionTransition protection_transition(bool old_live,
                                                  bool old_new,
                                                  bool live_new,
                                                  bool finite)
{
  if (!finite) return ProtectionTransition::Invalid;
  const unsigned pattern = unsigned(old_live) * 4 + unsigned(old_new) * 2 + unsigned(live_new);
  switch (pattern) {
    case 0: return ProtectionTransition::Unchanged;
    case 6: return ProtectionTransition::BeforePublication;
    case 3: return ProtectionTransition::PublicationOnly;
    case 5: return ProtectionTransition::Restored;
    case 7: return ProtectionTransition::AllDistinct;
    default: return ProtectionTransition::Invalid;
  }
}

struct Partition {
  Metrics selected_interior, selected_boundary, excluded_interior, excluded_boundary;

  Metrics &get(bool selected, bool boundary)
  {
    if (selected) {
      return boundary ? selected_boundary : selected_interior;
    }
    return boundary ? excluded_boundary : excluded_interior;
  }
};

/* A native stitching group identifies equivalent slots, not unique vertices.
 * Compare all unordered pairs in a bounded group; reject invalid/duplicate
 * membership before aggregation. No averaging or persistent writes. */
struct SeamMember {
  uint64_t slot = 0;
  bool selected = false;
  std::array<float, 3> raw{};
  std::array<float, 3> live{};
};

struct SeamPairs {
  Metrics raw;
  Metrics live;
};

struct SeamAudit {
  static constexpr int max_members = 64;
  uint64_t groups = 0, mixed_groups = 0, rejected_groups = 0;
  SeamPairs selected_pairs, excluded_pairs, mixed_pairs;

  bool observe(const SeamMember *members, const int count)
  {
    if (!members || count < 2 || count > max_members) {
      ++rejected_groups;
      return false;
    }
    bool selected = false, excluded = false;
    for (int i = 0; i < count; ++i) {
      for (int j = 0; j < i; ++j) {
        if (members[i].slot == members[j].slot) {
          ++rejected_groups;
          return false;
        }
      }
      selected |= members[i].selected;
      excluded |= !members[i].selected;
    }
    ++groups;
    mixed_groups += selected && excluded;
    for (int i = 0; i < count; ++i) {
      for (int j = 0; j < i; ++j) {
        const auto &a = members[i];
        const auto &b = members[j];
        SeamPairs &pairs = a.selected != b.selected ? mixed_pairs :
                           a.selected ? selected_pairs : excluded_pairs;
        pairs.raw.add(a.raw, b.raw);
        pairs.live.add(a.live, b.live);
      }
    }
    return true;
  }
};

}  // namespace blender::bke::multires_reconstruction_audit
