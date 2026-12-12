/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_fp32_compensated.hh"

#include <array>
#include <atomic>
#include <cfenv>
#include <cstdint>
#include <cstring>

namespace blender::bke::multires_fp32_compensated {

/* Only used by the explicitly requested, detached native reference build.
 * The current evaluator remains the reference and sole output producer. */
enum class Refusal : uint8_t {
  None, FastMath, Rounding, Underflow, Product, Final
};

inline Refusal shadow_environment_refusal()
{
#if defined(__FAST_MATH__) || defined(_M_FP_FAST)
  return Refusal::FastMath;
#else
  if (std::fegetround() != FE_TONEAREST) return Refusal::Rounding;
  /* Probe the worker without changing its FP environment. Use a bitwise
   * check for the multiplication result and an arithmetic check for
   * subnormal input handling. Neither test writes global FP state. */
  volatile float normal = std::numeric_limits<float>::min();
  volatile float half = 0.5f;
  volatile float sub = normal * half;
  const float stored = sub;
  uint32_t bits = 0;
  static_assert(sizeof(bits) == sizeof(stored));
  std::memcpy(&bits, &stored, sizeof(bits));
  return bits == 0x00400000u && sub + sub == normal ?
             Refusal::None : Refusal::Underflow;
#endif
}

inline bool shadow_environment_ok()
{
  return shadow_environment_refusal() == Refusal::None;
}

struct LowPointShadow {
  std::array<Pair, 3> residual{};
  uint64_t terms = 0;
  Refusal refusal = Refusal::None;

  template<typename V> void add_response(const V &response, float low)
  {
    if (terms++ == 0) refusal = shadow_environment_refusal();
    if (refusal != Refusal::None) return;
    for (int a = 0; a < 3; ++a) {
      if (!add_product(residual[a], response[a], low)) {
        refusal = Refusal::Product;
        return;
      }
    }
  }
};

/* Lifetime is a single synchronous, detached full CCG conversion. No
 * shared mutable accumulator; each worker owns its point on the stack.
 * Only scalar counts are shared. No candidate position or normal buffer. */
struct LowBuildShadow {
  std::atomic<uint64_t> visited{0}, active{0}, terms{0};
  std::atomic<uint64_t> exact{0}, mismatch{0}, refused{0}, invalid{0};
  std::atomic<uint64_t> refuse_fastmath{0}, refuse_rounding{0}, refuse_underflow{0},
      refuse_product{0}, refuse_final{0};

  void record_refusal(Refusal reason)
  {
    switch (reason) {
      case Refusal::FastMath: refuse_fastmath.fetch_add(1, std::memory_order_relaxed); break;
      case Refusal::Rounding: refuse_rounding.fetch_add(1, std::memory_order_relaxed); break;
      case Refusal::Underflow: refuse_underflow.fetch_add(1, std::memory_order_relaxed); break;
      case Refusal::Product: refuse_product.fetch_add(1, std::memory_order_relaxed); break;
      case Refusal::Final: refuse_final.fetch_add(1, std::memory_order_relaxed); break;
      case Refusal::None: return;
    }
    refused.fetch_add(1, std::memory_order_relaxed);
  }

  void invalid_reference()
  {
    visited.fetch_add(1, std::memory_order_relaxed);
    invalid.fetch_add(1, std::memory_order_relaxed);
  }

  template<typename V>
  void observe(const LowPointShadow &point, const V &limit, const V &displacement,
               const V &reference)
  {
    visited.fetch_add(1, std::memory_order_relaxed);
    for (int a = 0; a < 3; ++a) {
      if (!std::isfinite(reference[a])) {
        invalid.fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }
    if (!point.terms) return;
    active.fetch_add(1, std::memory_order_relaxed);
    terms.fetch_add(point.terms, std::memory_order_relaxed);
    if (point.refusal != Refusal::None) {
      record_refusal(point.refusal);
      return;
    }
    bool same = true;
    for (int a = 0; a < 3; ++a) {
      float candidate = 0.0f;
      if (!final_candidate(limit[a], displacement[a], point.residual[a], candidate)) {
        record_refusal(Refusal::Final);
        return;
      }
      const float expected = reference[a];
      same &= std::memcmp(&candidate, &expected, sizeof(float)) == 0;
    }
    (same ? exact : mismatch).fetch_add(1, std::memory_order_relaxed);
  }
};

}  // namespace blender::bke::multires_fp32_compensated
