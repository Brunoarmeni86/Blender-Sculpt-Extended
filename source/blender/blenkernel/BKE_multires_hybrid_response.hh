/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_separate_low_response.hh"

namespace blender::bke::multires_corrections::hybrid {
/* Proposal only: rows and columns are native reader/writer XYZ triples.
 * Never infer independence from matrix zeros or authorize publication.
 * Caller must establish identity, complete footprint and native replay. */
inline bool propose(const std::vector<std::vector<double>> &matrix,
                    const std::vector<double> &rhs,
                    std::vector<float> &out)
{
  if (matrix.size() == 3 && rhs.size() == 3 &&
      matrix[0].size() == 3 && matrix[1].size() == 3 && matrix[2].size() == 3) {
    std::array<symmetry::F3,3> columns{};
    bool exact_columns = true;
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        const double v = matrix[r][c];
        if (!std::isfinite(v) || std::abs(v) > double(std::numeric_limits<float>::max()))
          return false;
        columns[c][r] = float(v);
        exact_columns &= double(columns[c][r]) == v;
      }
    }
    symmetry::F3 candidate{};
    if (exact_columns && separate::propose_low({rhs[0],rhs[1],rhs[2]},columns,candidate)) {
      try {
        std::vector<float> staged(candidate.begin(),candidate.end());
        out.swap(staged);
        return true;
      }
      catch (...) { return false; }
    }
  }
  return separate::propose_coupled_low(matrix,rhs,out);
}
/* Assemble a bounded native response system from caller-provided readers.
 * Each callback must measure the actual target-level evaluator response.
 * A failed callback or solve leaves the caller's coefficients unchanged.
 * This helper neither discovers footprints nor installs correction stages. */
template<typename ReadRhs, typename ReadColumn>
bool propose_native(const size_t readers,
                    const size_t writers,
                    ReadRhs read_rhs,
                    ReadColumn read_column,
                    std::vector<float> &out)
{
  if (!readers || !writers || readers > 128 || writers > 128) return false;
  try {
    std::vector<std::vector<double>> matrix(readers * 3,
                                            std::vector<double>(writers * 3, 0.0));
    std::vector<double> rhs(readers * 3);
    for (size_t r = 0; r < readers; ++r) {
      symmetry::D3 target{};
      if (!read_rhs(r, target) || !symmetry::finite_vector(target)) return false;
      for (size_t a = 0; a < 3; ++a) rhs[r * 3 + a] = target[a];
      for (size_t w = 0; w < writers; ++w) {
        for (size_t a = 0; a < 3; ++a) {
          symmetry::F3 column{};
          if (!read_column(r, w, a, column) || !symmetry::finite_vector(column))
            return false;
          for (size_t j = 0; j < 3; ++j)
            matrix[r * 3 + j][w * 3 + a] = double(column[j]);
        }
      }
    }
    return propose(matrix, rhs, out);
  }
  catch (...) {
    return false;
  }
}
}  // namespace blender::bke::multires_corrections::hybrid
