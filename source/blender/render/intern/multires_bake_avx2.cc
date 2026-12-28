/* SPDX-FileCopyrightText: 2026 Blender Authors
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <immintrin.h>

namespace blender::render {
unsigned int multires_bake_avx2_coverage(const float *x, const float *y)
{
  unsigned int mask = 0;
  const __m256 epsilon = _mm256_set1_ps(-1.0e-6f);
  const __m256 one = _mm256_set1_ps(1.0f);
  for (int base = 0; base < 16; base += 8) {
    const __m256 u = _mm256_loadu_ps(x + base);
    const __m256 v = _mm256_loadu_ps(y + base);
    const __m256 w = _mm256_sub_ps(_mm256_sub_ps(one, u), v);
    const __m256 valid = _mm256_and_ps(
        _mm256_and_ps(_mm256_cmp_ps(u, epsilon, _CMP_GE_OQ),
                      _mm256_cmp_ps(v, epsilon, _CMP_GE_OQ)),
        _mm256_cmp_ps(w, epsilon, _CMP_GE_OQ));
    mask |= unsigned(_mm256_movemask_ps(valid)) << base;
  }
  return mask;
}
}  // namespace blender::render
