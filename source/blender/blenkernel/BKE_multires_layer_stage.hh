/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstring>

namespace blender::bke::multires_layers {

/* STABLE01-B1: a null active grid skips its addition. An allocated +0
 * grid still participates in native stack arithmetic. The caller must
 * compute 'added' using the native vector expression and exact prefix,
 * with the same level/layout and effective-layer order.
 * This only verifies a single sample's omission, not the whole descriptor. */
template<typename Value>
bool implicit_zero_sample_equivalent(const Value &delta,
                                     const Value &prefix,
                                     const Value &added)
{
  for (int axis = 0; axis < 3; ++axis) {
    const float d = delta[axis], p = prefix[axis], a = added[axis];
    if (d != 0.0f || std::signbit(d) || !std::isfinite(p) ||
        std::memcmp(&p, &a, sizeof(float)) != 0)
    {
      return false;
    }
  }
  return true;
}

/* B2a: bounded adjacent-representable-float search. The supplied oracle
 * must perform the actual forward arithmetic and compare exact bits.
 * No stores, tolerance or claim of exhaustiveness outside this cube.
 * Unchanged center is deliberately excluded (caller already tested it).
 * Keep the original dz/dy/dx traversal to preserve F22 diagnostics. */
struct AdjacentFloatWitness {
  bool found = false;
  unsigned tested = 0;
  std::array<float, 3> value{};
};

template<typename ExactReplay>
AdjacentFloatWitness find_adjacent_float_witness(const std::array<float, 3> &center,
                                                 const ExactReplay &exact)
{
  AdjacentFloatWitness result;
  for (float v : center) {
    if (!std::isfinite(v)) return result;
  }
  const auto adjacent = [](float v, int direction) {
    return direction == 0 ? v : std::nextafter(
        v, direction < 0 ? -std::numeric_limits<float>::infinity() :
                           std::numeric_limits<float>::infinity());
  };
  for (int dz = -1; dz <= 1; ++dz) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (!dx && !dy && !dz) continue;
        const std::array<float, 3> probe{
            adjacent(center[0], dx), adjacent(center[1], dy), adjacent(center[2], dz)};
        if (!std::isfinite(probe[0]) || !std::isfinite(probe[1]) ||
            !std::isfinite(probe[2])) continue;
        ++result.tested;
        if (exact(probe)) {
          result.found = true;
          result.value = probe;
          return result;
        }
      }
    }
  }
  return result;
}

/* S02b: deterministic first exact candidate. Callers offer candidates in
 * priority order, including their original value if it has not been tested.
 * This only records an exact witness against the supplied oracle. */
template<typename Value> struct ExactCandidateChoice {
  bool found = false;
  unsigned route = 0;
  Value value{};
  bool offer(const Value &candidate, unsigned candidate_route, bool exact)
  {
    if (found || !exact) return false;
    for (int axis = 0; axis < 3; ++axis) {
      if (!std::isfinite(candidate[axis])) return false;
    }
    value = candidate;
    route = candidate_route;
    found = true;
    return true;
  }
};

/* PERF02-A1: validate only the samples the exact-level publisher will store.
 * Dense staging can contain intentionally uninitialized, unselected entries.
 * This is a layout/value check, not a proof of complete writer coverage. */
template<typename Selected, typename Value>
bool exact_stage_slice_valid(int area,
                             uint64_t stage_size,
                             uint64_t offset,
                             uint64_t count,
                             bool packed,
                             const Selected &selected,
                             const Value &value)
{
  if (area <= 0 || !count || offset > stage_size || count > stage_size - offset ||
      (packed ? count > uint64_t(area) : count != uint64_t(area)))
  {
    return false;
  }
  uint64_t visited = 0;
  for (int i = 0; i < area; ++i) {
    if (!selected(i)) {
      continue;
    }
    const uint64_t index = packed ? visited : uint64_t(i);
    if (index >= count) {
      return false;
    }
    for (int axis = 0; axis < 3; ++axis) {
      if (!std::isfinite(value(offset + index, axis))) {
        return false;
      }
    }
    ++visited;
  }
  return visited != 0 && (!packed || visited == count);
}

/* Caller retains the validated selection, stage and destination for the
 * entire exchange. No allocation, lookup of native storage or failure
 * branch after the first store. */
template<typename Selected, typename Store>
void exact_stage_slice_store(int area, uint64_t offset, bool packed,
                             const Selected &selected, const Store &store)
{
  uint64_t visited = 0;
  for (int i = 0; i < area; ++i) {
    if (selected(i)) {
      store(i, offset + (packed ? visited : uint64_t(i)));
      ++visited;
    }
  }
}

}  // namespace blender::bke::multires_layers
