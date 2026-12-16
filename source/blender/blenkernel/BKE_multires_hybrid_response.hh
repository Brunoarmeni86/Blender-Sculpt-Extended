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
}  // namespace blender::bke::multires_corrections::hybrid
