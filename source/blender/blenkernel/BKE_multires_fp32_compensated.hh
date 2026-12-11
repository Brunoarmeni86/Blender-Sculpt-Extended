/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cmath>
#include <limits>

namespace blender::bke::multires_fp32_compensated {

/* Experimental candidate only. Not a correctly rounded arbitrary dot
 * product, not an admission witness. Requires IEEE binary32, round-to-nearest,
 * no reassociation/implicit contraction, and gradual underflow.
 * Existing native oracle must decide whether the result can be used. */
static_assert(std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24);

struct Pair {
  float hi = 0.0f;
  float lo = 0.0f;
};

inline Pair two_sum(float a, float b)
{
  const float s = a + b;
  const float v = s - a;
  const float e = (a - (s - v)) + (b - v);
  return {s, e};
}

inline bool finite(Pair p)
{
  return std::isfinite(p.hi) && std::isfinite(p.lo);
}

/* No mutable shared state; failed operations do not update the candidate.
 * A two-float expansion is bounded precision, not an exact superaccumulator. */
inline bool add(Pair &acc, float x)
{
  if (!finite(acc) || !std::isfinite(x)) return false;
  const Pair s = two_sum(acc.hi, x);
  const Pair t = two_sum(acc.lo, s.lo);
  const Pair u = two_sum(s.hi, t.hi);
  const Pair next = two_sum(u.hi, u.lo + t.lo);
  if (!finite(next)) return false;
  acc = next;
  return true;
}

/* Explicit float overload of fma obtains the rounded multiplication error.
 * Bound nonzero products away from overflow and underflow; out-of-scope
 * terms are refused, never silently dropped. This is intentionally more
 * conservative than all representable binary32 products. */
inline bool add_product(Pair &acc, float a, float b)
{
  if (!std::isfinite(a) || !std::isfinite(b) || !finite(acc)) return false;
  if (a == 0.0f || b == 0.0f) return true;
  if (!std::isnormal(a) || !std::isnormal(b)) return false;
  const float p = a * b;
  if (!std::isfinite(p) || std::abs(p) < 0x1p-75f || std::abs(p) > 0x1p75f)
    return false;
  const float e = std::fma(a, b, -p);
  Pair next = acc;
  if (!add(next, p) || !add(next, e)) return false;
  acc = next;
  return true;
}

/* Preserve the existing high-only result on an exactly zero correction,
 * including its signed-zero bits. Otherwise compensate the limit addition
 * as well. A separate independent native reference is still mandatory. */
inline bool final_candidate(float limit, float displacement, Pair residual, float &out)
{
  if (!std::isfinite(limit) || !std::isfinite(displacement) || !finite(residual))
    return false;
  const float legacy = limit + displacement;
  if (!std::isfinite(legacy)) return false;
  if (residual.hi == 0.0f && residual.lo == 0.0f) {
    out = legacy;
    return true;
  }
  Pair sum = two_sum(limit, displacement);
  if (!add(sum, residual.hi) || !add(sum, residual.lo)) return false;
  const float candidate = sum.hi + sum.lo;
  if (!std::isfinite(candidate)) return false;
  out = candidate;
  return true;
}

}  // namespace blender::bke::multires_fp32_compensated
