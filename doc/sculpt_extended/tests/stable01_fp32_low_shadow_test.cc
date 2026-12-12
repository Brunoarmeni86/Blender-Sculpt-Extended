/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_fp32_low_shadow.hh"
#include <cassert>
#include <iostream>
#if defined(__x86_64__) || defined(_M_X64)
#  include <xmmintrin.h>
#endif

using namespace blender::bke::multires_fp32_compensated;
using V = std::array<float, 3>;
/* Deliberately change only this standalone test thread, restoring both
 * the floating-point environment and the complete original MXCSR. */
static void test_worker_environment()
{
  std::fenv_t original{};
  assert(std::fegetenv(&original) == 0);
#if defined(__x86_64__) || defined(_M_X64)
  const unsigned original_mxcsr = _mm_getcsr();
  constexpr unsigned ftz = 1u << 15;
  constexpr unsigned daz = 1u << 6;
  const unsigned gradual = original_mxcsr & ~(ftz | daz);
#endif
  assert(std::fesetround(FE_DOWNWARD) == 0);
  assert(shadow_environment_refusal() == Refusal::Rounding);
  assert(std::fesetround(FE_TONEAREST) == 0);
#if defined(__x86_64__) || defined(_M_X64)
  _mm_setcsr(gradual);
  assert(shadow_environment_refusal() == Refusal::None);
  for (const unsigned mode : {ftz, daz, ftz | daz}) {
    _mm_setcsr(gradual | mode);
    assert(shadow_environment_refusal() == Refusal::Underflow);
    assert((_mm_getcsr() & (ftz | daz)) == mode);
  }
  _mm_setcsr(gradual);
  assert(shadow_environment_refusal() == Refusal::None);
#endif
  assert(std::fesetenv(&original) == 0);
#if defined(__x86_64__) || defined(_M_X64)
  _mm_setcsr(original_mxcsr);
  assert(_mm_getcsr() == original_mxcsr);
#endif
  std::cout << "FP32_WORKER_ENVIRONMENT PASS\n";
}

int main()
{
  assert(shadow_environment_ok());
  test_worker_environment();
  assert(shadow_environment_ok());
  LowBuildShadow audit;
  const V zero{}, base{1.0f, -0.0f, 0.0f};
  const V high{1.0f, 0.0f, 0.0f};
  LowPointShadow empty;
  audit.observe(empty, base, zero, high);
  LowPointShadow point;
  point.add_response(V{1, 0, 0}, 0x1p-24f);
  point.add_response(V{1, 0, 0}, 0x1p-25f);
  const V expected{std::nextafter(1.0f, 2.0f), 0.0f, 0.0f};
  audit.observe(point, base, zero, expected);
  audit.observe(point, base, zero, high);
  LowPointShadow refused;
  refused.add_response(V{0x1p-60f,0,0}, 0x1p-60f);
  audit.observe(refused, base, zero, high);
  audit.invalid_reference();
  audit.observe(empty, base, zero, V{std::numeric_limits<float>::quiet_NaN(),0,0});
  assert(audit.visited.load() == 6 && audit.active.load() == 3);
  assert(audit.terms.load() == 5 && audit.exact.load() == 1 &&
         audit.mismatch.load() == 1 && audit.refused.load() == 1 &&
         audit.invalid.load() == 2);
  assert(audit.refuse_product.load() == 1);
  LowBuildShadow causes;
  for (const Refusal reason : {Refusal::FastMath, Refusal::Rounding, Refusal::Underflow}) {
    LowPointShadow rejected;
    rejected.terms = 1;
    rejected.refusal = reason;
    causes.observe(rejected, base, zero, high);
  }
  causes.observe(point, V{std::numeric_limits<float>::infinity(),0,0}, zero, high);
  assert(causes.active.load() == 4 && causes.refused.load() == 4 &&
         causes.refuse_fastmath.load() == 1 && causes.refuse_rounding.load() == 1 &&
         causes.refuse_underflow.load() == 1 && causes.refuse_final.load() == 1 &&
         causes.exact.load() == 0 && causes.mismatch.load() == 0);
  std::cout << "FP32_LOW_SHADOW_COUNTERS PASS\n";
}
