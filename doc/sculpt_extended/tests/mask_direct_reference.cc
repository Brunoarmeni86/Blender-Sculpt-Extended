/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_mask_direct_v01_math.hh"
#include "../../../source/blender/blenkernel/BKE_multires_mask_preflight.hh"
#include <cassert>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static uint32_t bits(float v) { uint32_t n; std::memcpy(&n, &v, sizeof(n)); return n; }
static void test_mask_preflight()
{
  using blender::bke::multires_mask_preflight::validate;
  float values[12] = {};
  values[2] = -0.0f;
  bool signs[3] = {};
  int count = 0;
  auto mark = [&](int grid, bool sign) { signs[grid] = sign; ++count; };
  auto all = [](int) { return true; };
  assert(validate(values, 12, 3, 2, 4, all, mark));
  assert(count == 3 && signs[0] && !signs[1] && !signs[2]);
  for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                    std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity()}) {
    values[11] = bad;
    assert(!validate(values, 12, 3, 2, 4, all, mark));
    assert(validate(values, 12, 3, 2, 4, [](int g) { return g != 2; }, mark));
  }
  assert(!validate(values, 11, 3, 2, 4, all, mark));
  assert(!validate(values, 12, 3, 2, 3, all, mark));
  assert(!validate(nullptr, 12, 3, 2, 4, all, mark));
  assert(!validate(values, 12, -1, 2, 4, all, mark));
  assert(!validate(values, 12, 3, 4098, 4, all, mark));
  std::puts("T12_MASK_SOURCE_PREFLIGHT_PASS");
}
int main()
{
  test_mask_preflight();
  uint32_t state = 0x12345678;
  auto sample = [&]() {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8) / 16777215.0f;
  };
  constexpr int n = 4096;
  std::vector<float> old(n), factors(n), cur(n), ref(n);
  for (int pass = 0; pass < 128; ++pass) {
    const float strength = (sample() * 2.0f - 1.0f) * 2.0f;
    for (int i = 0; i < n; ++i) {
      old[i] = i % 17 == 0 ? 0.0f : i % 19 == 0 ? 1.0f : sample();
      factors[i] = i % 7 == 0 ? 0.0f : i % 11 == 0 ? 1.0f : sample();
    }
    ref = old;
    cur = old;
    if (strength > 0.0f) {
      for (float &v : cur) { v = 1.0f - v; }
    }
    for (int i = 0; i < n; ++i) { ref[i] += factors[i] * cur[i] * strength; }
    for (float &v : ref) { v = std::clamp(v, 0.0f, 1.0f); }
    for (int i = 0; i < n; ++i) {
      const float actual = blender::ed::sculpt_paint::mask_direct_v01::apply(old[i], factors[i], strength);
      if (bits(actual) != bits(ref[i])) {
        std::fprintf(stderr, "mask mismatch pass=%d i=%d ref=%a direct=%a\n", pass, i, double(ref[i]), double(actual));
        return 1;
      }
    }
  }
  std::puts("MASK_DIRECT_REFERENCE_PASS samples=524288");
}
