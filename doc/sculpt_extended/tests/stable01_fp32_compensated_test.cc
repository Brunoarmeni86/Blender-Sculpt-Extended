/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_fp32_compensated.hh"

#include <cassert>
#include <cfenv>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <type_traits>

using namespace blender::bke::multires_fp32_compensated;
static_assert(std::is_same_v<decltype(std::fma(1.0f, 1.0f, 1.0f)), float>);
static_assert(sizeof(Pair) == 2 * sizeof(float));

static uint32_t bits(float v)
{
  uint32_t b;
  std::memcpy(&b, &v, sizeof(b));
  return b;
}

int main()
{
  assert(std::fegetround() == FE_TONEAREST);
  {
    Pair a{};
    assert(add(a, 0x1p24f));
    assert(add(a, 1.0f));
    assert(add(a, -0x1p24f));
    assert(a.hi == 1.0f && a.lo == 0.0f);
  }
  {
    Pair a{};
    assert(add_product(a, 1.0f + 0x1p-23f, 1.0f - 0x1p-23f));
    assert(add(a, -1.0f));
    assert(a.hi == -0x1p-46f && a.lo == 0.0f);
  }
  {
    float out = 0.0f;
    assert(final_candidate(1.0f, 0x1p-24f, {0x1p-25f, 0.0f}, out));
    assert(bits(out) == bits(std::nextafter(1.0f, 2.0f)));
    assert(final_candidate(-0.0f, -0.0f, {}, out));
    assert(bits(out) == bits(-0.0f));
    assert(final_candidate(1.0f, 0x1p-24f, {}, out));
    assert(bits(out) == bits(1.0f));
  }
  {
    Pair a{1.0f, 0.0f};
    const Pair before = a;
    assert(!add_product(a, std::numeric_limits<float>::infinity(), 1.0f));
    assert(!add_product(a, 0x1p-60f, 0x1p-60f));
    assert(!add_product(a, 0x1p60f, 0x1p60f));
    assert(!add_product(a, std::numeric_limits<float>::denorm_min(), 1.0f));
    assert(bits(a.hi) == bits(before.hi) && bits(a.lo) == bits(before.lo));
    float out = 7.0f;
    assert(!final_candidate(std::numeric_limits<float>::infinity(), 1.0f, a, out));
    assert(out == 7.0f);
  }
  /* Reproducible bounded dyadic corpus. All exact products and sums fit
   * the independent binary64 test reference, not a runtime dependency.
   * Signed weights, mixed signs and 32 ordered contributions per case. */
  uint32_t state = 0x7183d029u;
  const auto next = [&]() {
    state = state * 1664525u + 1013904223u;
    return int((state >> 8) & 8191u) - 4096;
  };
  constexpr int cases = 4096;
  int naive_diff = 0, compensated_diff = 0;
  for (int i = 0; i < cases; ++i) {
    const float limit = float(next()) * 0x1p-8f;
    const float disp = float(next()) * 0x1p-8f;
    Pair residual{};
    float naive = 0.0f;
    double oracle = 0.0;
    for (int j = 0; j < 32; ++j) {
      const float response = float(next()) * 0x1p-12f;
      const float low = float(next()) * 0x1p-20f;
      assert(add_product(residual, response, low));
      naive += response * low;
      oracle += double(response) * double(low);
    }
    const float expected = oracle == 0.0 ? limit + disp :
        float((double(limit) + double(disp)) + oracle);
    float result = 0.0f;
    assert(final_candidate(limit, disp, residual, result));
    compensated_diff += bits(result) != bits(expected);
    naive_diff += bits((limit + disp) + naive) != bits(expected);
  }
  std::cout << "FP32_CANDIDATE cases=" << cases
            << " terms=" << cases * 32
            << " naive_diff=" << naive_diff
            << " compensated_diff=" << compensated_diff << '\n';
  assert(compensated_diff == 0);
  assert(naive_diff > 0);
}
