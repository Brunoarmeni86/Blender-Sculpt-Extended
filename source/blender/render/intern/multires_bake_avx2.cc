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
void multires_bake_avx2_grid(const float *u, const float *v,
                             const float *gx, const float *gy, float *x, float *y)
{
  for (int i = 0; i < 16; i += 8) {
    const __m256 a = _mm256_loadu_ps(u + i);
    const __m256 b = _mm256_loadu_ps(v + i);
    const __m256 c = _mm256_sub_ps(_mm256_sub_ps(_mm256_set1_ps(1.0f), a), b);
    const __m256 px = _mm256_add_ps(
        _mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(gx[0]), a),
                      _mm256_mul_ps(_mm256_set1_ps(gx[1]), b)),
        _mm256_mul_ps(_mm256_set1_ps(gx[2]), c));
    const __m256 py = _mm256_add_ps(
        _mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(gy[0]), a),
                      _mm256_mul_ps(_mm256_set1_ps(gy[1]), b)),
        _mm256_mul_ps(_mm256_set1_ps(gy[2]), c));
    _mm256_storeu_ps(x + i, px);
    _mm256_storeu_ps(y + i, py);
  }
}
/* Keep rounded barycentric coordinates in registers for coverage testing. */
unsigned int multires_bake_avx2_resolve_coverage(const float *x, const float *y,
                                                const double a, const double b,
                                                const double c, const double d,
                                                const double det, float *u, float *v)
{
  const __m256d divisor = _mm256_set1_pd(det);
  const __m128 epsilon = _mm_set1_ps(-1.0e-6f);
  const __m128 one = _mm_set1_ps(1.0f);
  unsigned int mask = 0;
  for (int i = 0; i < 16; i += 4) {
    const __m256d dx = _mm256_cvtps_pd(_mm_loadu_ps(x + i));
    const __m256d dy = _mm256_cvtps_pd(_mm_loadu_ps(y + i));
    const __m256d nu = _mm256_sub_pd(_mm256_mul_pd(_mm256_set1_pd(d), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(b), dy));
    const __m256d nv = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(-c), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(a), dy));
    const __m128 bu = _mm256_cvtpd_ps(_mm256_div_pd(nu, divisor));
    const __m128 bv = _mm256_cvtpd_ps(_mm256_div_pd(nv, divisor));
    const __m128 bw = _mm_sub_ps(_mm_sub_ps(one, bu), bv);
    const __m128 valid = _mm_and_ps(_mm_and_ps(_mm_cmpge_ps(bu, epsilon),
                                               _mm_cmpge_ps(bv, epsilon)),
                                    _mm_cmpge_ps(bw, epsilon));
    mask |= unsigned(_mm_movemask_ps(valid)) << i;
    _mm_storeu_ps(u + i, bu);
    _mm_storeu_ps(v + i, bv);
  }
  return mask;
}
/* Grid outputs are valid for fully covered four-lane groups only. */
unsigned int multires_bake_avx2_resolve_coverage_grid(const float *x, const float *y,
                                                const double a, const double b,
                                                const double c, const double d,
                                                const double det, float *u, float *v,
                                                const float *gx, const float *gy,
                                                float *grid_x, float *grid_y)
{
  const __m256d divisor = _mm256_set1_pd(det);
  const __m128 epsilon = _mm_set1_ps(-1.0e-6f);
  const __m128 one = _mm_set1_ps(1.0f);
  unsigned int mask = 0;
  for (int i = 0; i < 16; i += 4) {
    const __m256d dx = _mm256_cvtps_pd(_mm_loadu_ps(x + i));
    const __m256d dy = _mm256_cvtps_pd(_mm_loadu_ps(y + i));
    const __m256d nu = _mm256_sub_pd(_mm256_mul_pd(_mm256_set1_pd(d), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(b), dy));
    const __m256d nv = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(-c), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(a), dy));
    const __m128 bu = _mm256_cvtpd_ps(_mm256_div_pd(nu, divisor));
    const __m128 bv = _mm256_cvtpd_ps(_mm256_div_pd(nv, divisor));
    const __m128 bw = _mm_sub_ps(_mm_sub_ps(one, bu), bv);
    const __m128 valid = _mm_and_ps(_mm_and_ps(_mm_cmpge_ps(bu, epsilon),
                                               _mm_cmpge_ps(bv, epsilon)),
                                    _mm_cmpge_ps(bw, epsilon));
    mask |= unsigned(_mm_movemask_ps(valid)) << i;
    _mm_storeu_ps(u + i, bu);
    _mm_storeu_ps(v + i, bv);
    if (_mm_movemask_ps(valid) == 15) {
      const __m128 px = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_set1_ps(gx[0]), bu),
                     _mm_mul_ps(_mm_set1_ps(gx[1]), bv)),
          _mm_mul_ps(_mm_set1_ps(gx[2]), bw));
      const __m128 py = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_set1_ps(gy[0]), bu),
                     _mm_mul_ps(_mm_set1_ps(gy[1]), bv)),
          _mm_mul_ps(_mm_set1_ps(gy[2]), bw));
      _mm_storeu_ps(grid_x + i, px);
      _mm_storeu_ps(grid_y + i, py);
    }
  }
  return mask;
}
/* Axis inputs contain four values each, in native HQ sample order. */
unsigned int multires_bake_avx2_resolve_coverage_grid_axes(const float *x, const float *y,
                                                const double a, const double b,
                                                const double c, const double d,
                                                const double det, float *u, float *v,
                                                const float *gx, const float *gy,
                                                float *grid_x, float *grid_y)
{
  const __m256d divisor = _mm256_set1_pd(det);
  const __m128 epsilon = _mm_set1_ps(-1.0e-6f);
  const __m128 one = _mm_set1_ps(1.0f);
  unsigned int mask = 0;
  for (int i = 0; i < 16; i += 4) {
    const __m256d dx = _mm256_cvtps_pd(_mm_loadu_ps(x));
    const __m256d dy = _mm256_set1_pd(double(y[i / 4]));
    const __m256d nu = _mm256_sub_pd(_mm256_mul_pd(_mm256_set1_pd(d), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(b), dy));
    const __m256d nv = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(-c), dx),
                                     _mm256_mul_pd(_mm256_set1_pd(a), dy));
    const __m128 bu = _mm256_cvtpd_ps(_mm256_div_pd(nu, divisor));
    const __m128 bv = _mm256_cvtpd_ps(_mm256_div_pd(nv, divisor));
    const __m128 bw = _mm_sub_ps(_mm_sub_ps(one, bu), bv);
    const __m128 valid = _mm_and_ps(_mm_and_ps(_mm_cmpge_ps(bu, epsilon),
                                               _mm_cmpge_ps(bv, epsilon)),
                                    _mm_cmpge_ps(bw, epsilon));
    mask |= unsigned(_mm_movemask_ps(valid)) << i;
    _mm_storeu_ps(u + i, bu);
    _mm_storeu_ps(v + i, bv);
    if (_mm_movemask_ps(valid) == 15) {
      const __m128 px = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_set1_ps(gx[0]), bu),
                     _mm_mul_ps(_mm_set1_ps(gx[1]), bv)),
          _mm_mul_ps(_mm_set1_ps(gx[2]), bw));
      const __m128 py = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_set1_ps(gy[0]), bu),
                     _mm_mul_ps(_mm_set1_ps(gy[1]), bv)),
          _mm_mul_ps(_mm_set1_ps(gy[2]), bw));
      _mm_storeu_ps(grid_x + i, px);
      _mm_storeu_ps(grid_y + i, py);
    }
  }
  return mask;
}
}  // namespace blender::render
