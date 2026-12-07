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

/* S02d: solve only the independently measured object-space change,
 * anchored to the previous active payload. A zero change preserves the
 * previous float bits, including signed zero. This is a candidate, not an
 * inverse of all rounded stack operations or a seam solution. */
using ResidualTriple = std::array<double, 3>;
/* Shared rounded-payload proposal for both direct and cached-dual frames.
 * A zero component keeps the original bits, including signed zero. */
inline bool anchored_displacement_from_delta(
    const std::array<float,3> &old, const ResidualTriple &delta,
    double strength, std::array<float,3> &result, bool nudge_stalled = false)
{
  if (!std::isfinite(strength) || std::abs(strength)<1e-6) return false;
  for (int i=0;i<3;++i) {
    if (!std::isfinite(old[i]) || !std::isfinite(delta[i])) return false;
  }
  std::array<float,3> candidate{};
  for (int i = 0; i < 3; ++i) {
    const double v = double(old[i]) + delta[i]/strength;
    if (!std::isfinite(v) || std::abs(v) > std::numeric_limits<float>::max()) return false;
    candidate[i] = delta[i] == 0 ? old[i] : float(v);
  }
  /* If all axes rounded back to the original bits, try one adjacent
   * representable value in the direction of the strongest normalized
   * displacement. Never nudge an exactly zero correction. */
  if (nudge_stalled && std::memcmp(old.data(),candidate.data(),3*sizeof(float)) == 0) {
    double best = 0;
    int axis = -1;
    float adjacent = 0.0f;
    for (int i = 0; i < 3; ++i) {
      const double step = delta[i]/strength;
      if (step == 0) continue;
      const float next = std::nextafter(old[i],step > 0 ?
          std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity());
      if (!std::isfinite(next)) continue;
      const double distance = std::abs(double(next)-old[i]);
      if (distance == 0) continue;
      const double score = std::abs(step)/distance;
      if (score > best) { best = score; axis = i; adjacent = next; }
    }
    if (axis >= 0) candidate[axis] = adjacent;
  }
  result = candidate;
  return true;
}

/* Existing Commit Frame Cache stores inverse rows, not tangent columns.
 * This is a separate proposal arithmetic route, never an exact inverse
 * witness. The same independent float gate must accept the candidate. */
inline bool anchored_displacement_candidate_dual(
    const std::array<float,3> &old, const ResidualTriple &change,
    const ResidualTriple &dx,const ResidualTriple &dy,const ResidualTriple &dz,
    double strength,std::array<float,3> &result,bool nudge_stalled = false)
{
  const auto dot = [&](const ResidualTriple &v) {
    return change[0]*v[0]+change[1]*v[1]+change[2]*v[2];
  };
  for (int i=0;i<3;++i) {
    if (!std::isfinite(change[i]) || !std::isfinite(dx[i]) ||
        !std::isfinite(dy[i]) || !std::isfinite(dz[i])) return false;
  }
  return anchored_displacement_from_delta(old,{dot(dx),dot(dy),dot(dz)},
                                          strength,result,nudge_stalled);
}

inline bool anchored_displacement_candidate(
    const std::array<float, 3> &old,
    const ResidualTriple &change,
    const ResidualTriple &x, const ResidualTriple &y, const ResidualTriple &z,
    const double strength, std::array<float, 3> &result,
    bool nudge_stalled = false)
{
  if (!std::isfinite(strength) || std::abs(strength) < 1e-6) return false;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(old[i]) || !std::isfinite(change[i]) ||
        !std::isfinite(x[i]) || !std::isfinite(y[i]) || !std::isfinite(z[i])) return false;
  }
  if (change[0] == 0 && change[1] == 0 && change[2] == 0) {
    result = old;
    return true;
  }
  const auto det = [](const ResidualTriple &a, const ResidualTriple &b,
                      const ResidualTriple &c) {
    return a[0]*(b[1]*c[2]-b[2]*c[1]) -
           b[0]*(a[1]*c[2]-a[2]*c[1]) +
           c[0]*(a[1]*b[2]-a[2]*b[1]);
  };
  const double d = det(x,y,z);
  if (!std::isfinite(d) || std::abs(d) < 1e-12) return false;
  const ResidualTriple delta{det(change,y,z)/d,det(x,change,z)/d,det(x,y,change)/d};
  return anchored_displacement_from_delta(old,delta,strength,result,nudge_stalled);
}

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
