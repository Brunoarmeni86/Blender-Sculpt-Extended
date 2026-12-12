/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_tangent_low_stable01.hh"
#include "BKE_multires_weighted_low_stable01.hh"
#include <array>
#include <vector>

namespace blender::bke::multires_corrections::symmetry {
using F3 = std::array<float, 3>;
using D3 = std::array<double, 3>;

template<class V> bool finite_vector(const V &v)
{
  for (auto x : v) if (!std::isfinite(x)) return false;
  return true;
}

inline bool exact(const F3 &a, const F3 &b)
{
  for (int i = 0; i < 3; ++i) if (!same_float(a[i], b[i])) return false;
  return true;
}

/* Model a target for an isolated effective contribution, using separately
 * measured, unrounded responses supplied by the caller. Never subtract
 * two rounded CCG positions to invent an active layer response. The model
 * is not a native Axis solver or a publication decision. */
inline bool mirror_response_target(const D3 &without_active,
                                   const D3 &source_active,
                                   const D3 &destination_active,
                                   const F3 &original,
                                   const D3 &unit_normal,
                                   float mask,
                                   bool hidden,
                                   F3 &out)
{
  if (!finite_vector(without_active) || !finite_vector(source_active) ||
      !finite_vector(destination_active) || !finite_vector(original) ||
      !finite_vector(unit_normal) || !std::isfinite(mask) || mask < 0 || mask > 1)
    return false;
  double norm = 0, dot = 0;
  F3 before{};
  for (int a = 0; a < 3; ++a) {
    norm += unit_normal[a] * unit_normal[a];
    dot += source_active[a] * unit_normal[a];
    const double value = without_active[a] + destination_active[a];
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
      return false;
    before[a] = float(value);
  }
  if (!std::isfinite(dot) || !std::isfinite(norm) || std::abs(norm - 1.0) > 1e-10 ||
      !exact(before, original)) return false;
  if (hidden || mask == 1) {
    out = original;
    return true;
  }
  F3 candidate{};
  for (int a = 0; a < 3; ++a) {
    const double mirrored = source_active[a] - 2.0 * dot * unit_normal[a];
    const double contribution = destination_active[a] +
        (1.0 - double(mask)) * (mirrored - destination_active[a]);
    const double target = without_active[a] + contribution;
    if (!std::isfinite(target) || std::abs(target) > std::numeric_limits<float>::max())
      return false;
    candidate[a] = float(target);
  }
  out = candidate;
  return true;
}

/* Native float32 displacement has already undergone layer composition and
 * tangent transformation. Only the final addition/Low accumulation is
 * unrounded here. This marginal is conditional, not a pure layer derivative. */
struct RawPoint {
  F3 limit, displacement, final;
  D3 low;
};

inline bool raw_sum(const RawPoint &point, D3 &out)
{
  if (!finite_vector(point.limit) || !finite_vector(point.displacement) ||
      !finite_vector(point.final) || !finite_vector(point.low)) return false;
  D3 candidate{};
  for (int a=0;a<3;++a) {
    candidate[a]=(double(point.limit[a])+double(point.displacement[a]))+point.low[a];
    if (!std::isfinite(candidate[a]) ||
        std::abs(candidate[a])>std::numeric_limits<float>::max()) return false;
    const float rounded=point.low[a]==0.0 ?
        point.limit[a]+point.displacement[a] : float(candidate[a]);
    if (!same_float(rounded,point.final[a])) return false;
  }
  out=candidate;
  return true;
}

inline bool native_marginal(const RawPoint &full,const RawPoint &muted,
                            D3 &baseline,D3 &response)
{
  D3 full_sum{},muted_sum{},difference{};
  if (!exact(full.limit,muted.limit) || !raw_sum(full,full_sum) ||
      !raw_sum(muted,muted_sum)) return false;
  for (int a=0;a<3;++a) {
    difference[a]=(double(full.displacement[a])-double(muted.displacement[a]))+
                  (full.low[a]-muted.low[a]);
    const double rebuilt=muted_sum[a]+difference[a];
    if (!std::isfinite(rebuilt) ||
        std::abs(rebuilt)>std::numeric_limits<float>::max() ||
        !same_float(float(rebuilt),full.final[a])) return false;
  }
  baseline=muted_sum;
  response=difference;
  return true;
}

/* Propose absolute Low for one interior writer against a native High/Axis
 * lane with the active Low removed. Other Low is still in the raw sum.
 * The native binder must independently verify rounding and reachability. */
inline bool propose_interior_low(const RawPoint &without_active_low,
                                 const F3 &target,
                                 const std::array<F3,3> &columns,
                                 F3 &out)
{
  D3 baseline{};
  if (!raw_sum(without_active_low,baseline) || !finite_vector(target)) return false;
  std::vector<std::vector<double>> matrix(3,std::vector<double>(3));
  std::vector<double> rhs(3);
  for (int c=0;c<3;++c) {
    if (!finite_vector(columns[c])) return false;
    for (int a=0;a<3;++a) matrix[a][c]=columns[c][a];
    rhs[c]=double(target[c])-baseline[c];
  }
  if (exact(without_active_low.final,target)) {
    out={};
    return true;
  }
  std::vector<float> solved;
  if (!solve_tangent_low(matrix,rhs,solved) || solved.size()!=3) return false;
  F3 candidate{solved[0],solved[1],solved[2]};
  if (!finite_vector(candidate)) return false;
  out=candidate;
  return true;
}

/* Propose High by applying a native local response to the desired position
 * delta. Float32 layer accumulation is nonlinear: this is only an initial
 * candidate and must be reevaluated before solving the remaining Low. */
inline bool propose_interior_high(const RawPoint &before,const F3 &target,
                                  const F3 &old_high,
                                  const std::array<F3,3> &columns,F3 &out)
{
  if (!finite_vector(old_high)) return false;
  F3 delta{};
  if (!propose_interior_low(before,target,columns,delta)) return false;
  F3 candidate{};
  for (int a=0;a<3;++a) {
    candidate[a]=old_high[a]+delta[a];
    if (!std::isfinite(candidate[a])) return false;
  }
  out=candidate;
  return true;
}

struct Witness {
  /* All these samples are from an independently specified reader closure.
   * Positions for other-only reconstruction (active disabled) must remain
   * identical. Protected samples have target == original full surface. */
  F3 target;
  F3 other_only;
  bool protected_sample = false;
};

/* D3/D4 detached proposal and verification. Matrix has the native Low
 * responses after the High/Axis candidate is separately evaluated.
 * The callback must reconstruct the candidate independently, including
 * protected/other-only readers; it must not just echo the target.
 * No global state, master writes, or publication authorization. */
template<class Reconstruct>
bool propose_low_verified(const std::vector<std::vector<double>> &matrix,
                          const std::vector<double> &rhs,
                          const std::vector<Witness> &witnesses,
                          Reconstruct reconstruct,
                          std::vector<float> &out)
{
  if (matrix.empty() || matrix.size() != rhs.size() || matrix.size() > 384 ||
      witnesses.empty() || witnesses.size() > 512) return false;
  const size_t cols = matrix.front().size();
  if (!cols || cols > 384 || cols % 3 || matrix.size() % 3) return false;
  try {
    bool zero = true;
    for (size_t r = 0; r < matrix.size(); ++r) {
      if (matrix[r].size() != cols || !std::isfinite(rhs[r])) return false;
      zero &= rhs[r] == 0.0;
      for (double v : matrix[r]) if (!std::isfinite(v)) return false;
    }
    for (const auto &w : witnesses)
      if (!finite_vector(w.target) || !finite_vector(w.other_only)) return false;
    std::vector<float> candidate;
    if (zero) candidate.assign(cols, 0.0f);
    else if (!solve_tangent_low(matrix, rhs, candidate) || candidate.size() != cols)
      return false;
    std::vector<F3> full, other;
    if (!reconstruct(candidate, full, other) ||
        full.size() != witnesses.size() || other.size() != witnesses.size())
      return false;
    for (size_t j = 0; j < witnesses.size(); ++j) {
      if (!exact(full[j], witnesses[j].target) ||
          !exact(other[j], witnesses[j].other_only)) return false;
    }
    out.swap(candidate);
    return true;
  }
  catch (...) {
    return false;
  }
}
}  // namespace blender::bke::multires_corrections::symmetry
