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
  double scale = 0.0, error = 0.0;
  for (int a = 0; a < 3; a++) {
    scale = std::max(scale, std::abs(expected[a]));
    error = std::max(error, std::abs(expected[a] - actual[a]));
  }
  return std::isfinite(error) && error <= scale * 1e-6;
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

}  // namespace blender::bke::multires_corrections::separate
