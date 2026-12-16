/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace blender::bke::multires_corrections {

/* Bounded proposal solver, NOT a proof of reachability or a publication
 * decision. The independent full native reconstruction decides acceptance.
 * Successive orthogonal projections work on the small coupled system of
 * raw reader equations; no regularization that erases tiny residuals. */
enum class TangentLowConvergence { Global, Componentwise };

inline bool solve_tangent_low(const std::vector<std::vector<double>> &matrix,
                              const std::vector<double> &rhs,
                              std::vector<float> &result,
                              const TangentLowConvergence convergence =
                                  TangentLowConvergence::Global)
{
  result.clear();
  if (matrix.empty() || matrix.size() != rhs.size() || matrix.size() > 384) return false;
  const size_t cols = matrix.front().size();
  if (!cols || cols > 384) return false;
  std::vector<double> norms(matrix.size(), 0.0), x(cols, 0.0);
  double scale = 0.0;
  for (size_t r = 0; r < matrix.size(); ++r) {
    if (matrix[r].size() != cols || !std::isfinite(rhs[r])) return false;
    scale = std::max(scale, std::abs(rhs[r]));
    for (double a : matrix[r]) {
      if (!std::isfinite(a)) return false;
      norms[r] += a * a;
    }
    if (!std::isfinite(norms[r]) || (norms[r] == 0.0 && rhs[r] != 0.0)) return false;
  }
  if (scale == 0.0) return false;
  for (int pass = 0; pass < 256; ++pass) {
    for (size_t r = 0; r < matrix.size(); ++r) {
      if (!norms[r]) continue;
      double residual = rhs[r];
      for (size_t c = 0; c < cols; ++c) residual -= matrix[r][c] * x[c];
      const double step = residual / norms[r];
      if (!std::isfinite(step)) return false;
      for (size_t c = 0; c < cols; ++c) x[c] += step * matrix[r][c];
    }
    double error = 0.0;
    bool componentwise_converged = true;
    for (size_t r = 0; r < matrix.size(); ++r) {
      double residual = rhs[r];
      for (size_t c = 0; c < cols; ++c) residual -= matrix[r][c] * x[c];
      if (!std::isfinite(residual)) return false;
      error = std::max(error, std::abs(residual));
      /* Separate validates every response component independently. A large
       * reader must not terminate the proposal while a tiny reader is still
       * inaccurate. Zero RHS rows retain an exact-zero stopping budget. */
      componentwise_converged &= std::abs(residual) <= std::abs(rhs[r]) * 1.0e-12;
    }
    if (convergence == TangentLowConvergence::Componentwise ? componentwise_converged :
                                                            error <= scale * 1.0e-12)
      break;
  }
  for (double v : x) {
    if (!std::isfinite(v) || std::abs(v) > std::numeric_limits<float>::max()) {
      result.clear();
      return false;
    }
    result.push_back(float(v));
  }
  return true;
}

}  // namespace blender::bke::multires_corrections
