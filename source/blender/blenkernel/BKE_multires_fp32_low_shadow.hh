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
inline bool shadow_environment_ok()
{
#if defined(__FAST_MATH__) || defined(_M_FP_FAST)
  return false;
#else
  if (std::fegetround() != FE_TONEAREST) return false;
  /* Detect flush-to-zero and denormals-are-zero on this worker. Volatile
   * inputs prevent constant evaluation of the environment check. */
  volatile float normal = std::numeric_limits<float>::min();
  volatile float half = 0.5f;
  volatile float sub = normal * half;
  return sub != 0.0f && sub + sub == normal;
#endif
}

struct LowPointShadow {
  std::array<Pair, 3> residual{};
  uint64_t terms = 0;
  bool valid = true;

  template<typename V> void add_response(const V &response, float low)
  {
    if (terms++ == 0) valid = shadow_environment_ok();
    if (!valid) return;
    for (int a = 0; a < 3; ++a) {
      if (!add_product(residual[a], response[a], low)) {
        valid = false;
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
    bool valid = point.valid, same = true;
    for (int a = 0; valid && a < 3; ++a) {
      float candidate = 0.0f;
      valid = final_candidate(limit[a], displacement[a], point.residual[a], candidate);
      if (valid) {
        const float expected = reference[a];
        same &= std::memcmp(&candidate, &expected, sizeof(float)) == 0;
      }
    }
    (valid ? (same ? exact : mismatch) : refused).fetch_add(1, std::memory_order_relaxed);
  }
};

}  // namespace blender::bke::multires_fp32_compensated
