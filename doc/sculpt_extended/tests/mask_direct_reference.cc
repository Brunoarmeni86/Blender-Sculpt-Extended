/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_mask_direct_v01_math.hh"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static uint32_t bits(float v) { uint32_t n; std::memcpy(&n, &v, sizeof(n)); return n; }
int main()
{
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
