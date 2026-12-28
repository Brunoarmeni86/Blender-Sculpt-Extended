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
/* Input differences are rounded to float by the caller, as in the native solver. */
void multires_bake_avx2_resolve(const float *x, const float *y,
                               const double a, const double b,
                               const double c, const double d, const double det,
                               float *u, float *v)
{
  const __m256d divisor = _mm256_set1_pd(det);
  for (int i = 0; i < 16; i += 4) {
    const __m256d dx = _mm256_cvtps_pd(_mm_loadu_ps(x + i));
    const __m256d dy = _mm256_cvtps_pd(_mm_loadu_ps(y + i));
    const __m256d nu = _mm256_sub_pd(_mm256_mul_pd(_mm256_set1_pd(d), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(b), dy));
    const __m256d nv = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(-c), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(a), dy));
    _mm_storeu_ps(u + i, _mm256_cvtpd_ps(_mm256_div_pd(nu, divisor)));
    _mm_storeu_ps(v + i, _mm256_cvtpd_ps(_mm256_div_pd(nv, divisor)));
  }
}
}  // namespace blender::render
