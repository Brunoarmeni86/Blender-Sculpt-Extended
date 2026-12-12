/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_symmetry_response.hh"

namespace blender::bke::multires_corrections::separate {

/* Fixed-state native response proposal. Do not recover Low by subtracting
 * two rounded positions: their equality can hide a nonzero correction.
 * Form the difference of the original unrounded lanes before summation.
 * No Axis conversion, no future-strength or publication authorization. */
inline bool response_rhs(const symmetry::RawPoint &source,
                         const symmetry::RawPoint &child_without_low,
                         symmetry::D3 &rhs)
{
  symmetry::D3 source_sum{}, child_sum{}, candidate{};
  if (!symmetry::raw_sum(source, source_sum) ||
      !symmetry::raw_sum(child_without_low, child_sum))
    return false;
  for (int a = 0; a < 3; a++) {
    if (child_without_low.low[a] != 0.0) return false;
    candidate[a] = ((double(source.limit[a]) - double(child_without_low.limit[a])) +
                    (double(source.displacement[a]) -
                     double(child_without_low.displacement[a]))) + source.low[a];
  }
  if (!symmetry::finite_vector(candidate)) return false;
  rhs = candidate;
  return true;
}

/* Relative error bound for the unrounded response, not for the absolute
 * world position. No fixed epsilon that erases tiny corrections. The
 * complete exact native raw and stitched oracle remains mandatory. */
inline bool response_matches(const symmetry::D3 &expected,
                             const symmetry::D3 &actual)
{
  if (!symmetry::finite_vector(expected) || !symmetry::finite_vector(actual))
    return false;
  for (int a = 0; a < 3; a++) {
    const double error = std::abs(expected[a] - actual[a]);
    /* A large component must not conceal a lost sub-ULP component on
     * another axis. Zero components have an exact zero response budget. */
    if (!std::isfinite(error) || error > std::abs(expected[a]) * 1e-6 ||
        (expected[a] != 0.0 && actual[a] == 0.0))
      return false;
  }
  return true;
}

inline bool propose_low(const symmetry::D3 &rhs,
                        const std::array<symmetry::F3, 3> &columns,
                        symmetry::F3 &out)
{
  if (!symmetry::finite_vector(rhs)) return false;
  std::vector<std::vector<double>> matrix(3, std::vector<double>(3));
  std::vector<double> values(rhs.begin(), rhs.end());
  for (int c = 0; c < 3; c++) {
    if (!symmetry::finite_vector(columns[c])) return false;
    for (int r = 0; r < 3; r++) matrix[r][c] = columns[c][r];
  }
  symmetry::F3 candidate{};
  if (rhs[0] != 0.0 || rhs[1] != 0.0 || rhs[2] != 0.0) {
    std::vector<float> solved;
    if (!solve_tangent_low(matrix, values, solved) || solved.size() != 3)
      return false;
    std::copy(solved.begin(), solved.end(), candidate.begin());
  }
  symmetry::D3 reconstructed{};
  for (int r = 0; r < 3; r++)
    for (int c = 0; c < 3; c++)
      reconstructed[r] += matrix[r][c] * double(candidate[c]);
  if (!response_matches(rhs, reconstructed)) return false;
  out = candidate;
  return true;
}

/* Coupled per-face writer system. Rows are native raw reader components;
 * columns are the three Low components of each admitted writer.
 * Independent reconstruction is still required. Do not return an
 * approximate least-squares result when any reader equation disagrees. */
inline bool propose_coupled_low(const std::vector<std::vector<double>> &matrix,
                                const std::vector<double> &rhs,
                                std::vector<float> &out)
{
  if (matrix.empty() || matrix.size() != rhs.size() || matrix.size() > 384 ||
      matrix.size() % 3 != 0)
    return false;
  const size_t cols = matrix.front().size();
  if (!cols || cols > 384 || cols % 3 != 0) return false;
  try {
    bool zero = true;
    for (size_t r = 0; r < matrix.size(); r++) {
      if (matrix[r].size() != cols || !std::isfinite(rhs[r])) return false;
      zero &= rhs[r] == 0.0;
      for (double v : matrix[r]) if (!std::isfinite(v)) return false;
    }
    std::vector<float> candidate;
    if (zero) candidate.assign(cols, 0.0f);
    else if (!solve_tangent_low(matrix, rhs, candidate) || candidate.size() != cols)
      return false;
    for (size_t r = 0; r < matrix.size(); r += 3) {
      symmetry::D3 expected{}, actual{};
      for (size_t a = 0; a < 3; a++) {
        expected[a] = rhs[r+a];
        for (size_t c = 0; c < cols; c++)
          actual[a] += matrix[r+a][c] * double(candidate[c]);
      }
      if (!response_matches(expected, actual)) return false;
    }
    out.swap(candidate);
    return true;
  }
  catch (...) {
    return false;
  }
}

}  // namespace blender::bke::multires_corrections::separate
