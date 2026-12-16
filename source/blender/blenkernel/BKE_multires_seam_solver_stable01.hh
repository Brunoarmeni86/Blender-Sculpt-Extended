/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <utility>

/* Bounded proposal generator for detached seam trials. Neither the matrix
 * nor the result grants publication authority. Hard output constraints
 * are checked by an independent reconstruction, not by this approximation. */
namespace blender::bke::multires_seam_solver {
constexpr std::size_t legacy_max_writes = 2;
/* RC2A: storage ceiling only; native legacy selection stays at two. */
constexpr std::size_t max_writes = 4;
constexpr std::size_t max_columns = 3 * max_writes;
constexpr std::size_t max_rows = 384;
using Step = std::array<double, max_columns>;
using QuantizedPayload = std::array<float, max_columns>;

/* Visit the rounded center, then its closest representable alternatives.
 * For up to two writers, exercise every combination within one ULP.
 * Wider groups use one- and two-axis moves to keep the search bounded. */
template<typename Visit>
bool visit_quantized_neighbors(const QuantizedPayload &center, std::size_t columns, Visit visit)
{
  if (columns == 0 || columns > center.size()) return false;
  std::array<std::array<float, 5>, max_columns> adjacent{};
  const float infinity = std::numeric_limits<float>::infinity();
  for (std::size_t col = 0; col < columns; ++col) {
    const float value = center[col];
    if (!std::isfinite(value)) return false;
    const float down = std::nextafter(value, -infinity);
    const float up = std::nextafter(value, infinity);
    adjacent[col] = {value, down, up, std::nextafter(down, -infinity),
                     std::nextafter(up, infinity)};
  }
  if (visit(center)) return true;
  if (columns <= 3 * legacy_max_writes) {
    std::size_t combinations = 1;
    for (std::size_t col = 0; col < columns; ++col) combinations *= 3;
    for (std::size_t code = 1; code < combinations; ++code) {
      auto candidate = center;
      std::size_t digits = code;
      for (std::size_t col = 0; col < columns && digits; ++col, digits /= 3) {
        candidate[col] = adjacent[col][digits % 3];
      }
      if (visit(candidate)) return true;
    }
  }
  else {
    for (std::size_t i = 0; i < columns; ++i) {
      for (int first = 1; first <= 2; ++first) {
        auto candidate = center;
        candidate[i] = adjacent[i][first];
        if (visit(candidate)) return true;
        for (std::size_t j = i + 1; j < columns; ++j) {
          for (int second = 1; second <= 2; ++second) {
            candidate[j] = adjacent[j][second];
            if (visit(candidate)) return true;
          }
          candidate[j] = center[j];
        }
      }
    }
  }
  for (std::size_t col = 0; col < columns; ++col) {
    for (int step = 3; step <= 4; ++step) {
      auto candidate = center;
      candidate[col] = adjacent[col][step];
      if (visit(candidate)) return true;
    }
  }
  return false;
}

inline bool writable(bool owned_private_page, bool selected, bool hidden, float mask)
{
  return owned_private_page && selected && !hidden && std::isfinite(mask) &&
         mask >= 0.0f && mask < 1.0f;
}

struct System {
  std::size_t rows = 0, columns = 0;
  std::array<Step, max_rows> jacobian{};
  std::array<double, max_rows> residual{};
  Step limits{};
};

/* Conservative connected components of overlapping output footprints.
 * A component is a scheduling/census hint, not independent writer authority.
 * Fail closed on incomplete coverage or budget; no partial partition. */
struct ComponentCensus {
  bool complete=false;
  std::size_t components=0,largest=0,unique_slots=0,visits=0;
};
template<typename Footprint>
ComponentCensus overlap_components(std::size_t targets,std::size_t unique_budget,
                                   std::size_t visit_budget,Footprint footprint,
                                   std::vector<std::size_t> *partition = nullptr)
{
  if (!targets || targets>128 || !unique_budget || !visit_budget) return {};
  std::array<std::size_t,128> parent{},sizes{};
  for (std::size_t i=0;i<targets;++i) parent[i]=i;
  const auto root=[&](std::size_t i) {
    while (parent[i]!=i) { parent[i]=parent[parent[i]]; i=parent[i]; }
    return i;
  };
  std::unordered_map<uint64_t,std::size_t> owners;
  std::vector<uint64_t> slots;
  std::size_t visits=0;
  for (std::size_t i=0;i<targets;++i) {
    slots.clear();
    if (!footprint(i,slots) || slots.empty() || slots.size()>visit_budget-visits) return {};
    visits+=slots.size();
    for (uint64_t slot : slots) {
      auto it=owners.find(slot);
      if (it==owners.end()) {
        if (owners.size()>=unique_budget) return {};
        owners.emplace(slot,i);
      }
      else {
        const std::size_t a=root(i),b=root(it->second);
        if (a!=b) parent[std::max(a,b)]=std::min(a,b);
      }
    }
  }
  for (std::size_t i=0;i<targets;++i) ++sizes[root(i)];
  ComponentCensus result;
  result.complete=true;
  result.unique_slots=owners.size();
  result.visits=visits;
  for (std::size_t size : sizes) {
    if (size) { ++result.components; result.largest=std::max(result.largest,size); }
  }
  /* HYBRID02: deterministic root labels, committed only after complete
   * conservative coverage. Labels are scheduling hints, not authority. */
  if (partition) {
    std::vector<std::size_t> labels(targets);
    for (std::size_t i = 0; i < targets; ++i) labels[i] = root(i);
    partition->swap(labels);
  }
  return result;
}

/* RC2A: append a deterministic subset of already admitted writers.
 * The caller supplies conservative impact overlap; this is scheduling
 * only, not a certificate of independence or write authority. */
inline bool append_connected_writers(std::vector<uint64_t> &writers,
                                     const std::vector<uint64_t> &eligible,
                                     bool overlaps,
                                     std::size_t limit)
{
  if (!overlaps || !limit || limit > max_writes || writers.empty() ||
      writers.size() > limit ||
      !std::is_sorted(writers.begin(), writers.end()) ||
      std::adjacent_find(writers.begin(), writers.end()) != writers.end() ||
      !std::is_sorted(eligible.begin(), eligible.end())) return false;
  const std::size_t old = writers.size();
  for (uint64_t slot : eligible) {
    if (writers.size() == limit) break;
    const auto it = std::lower_bound(writers.begin(), writers.end(), slot);
    if (it == writers.end() || *it != slot) writers.insert(it, slot);
  }
  return writers.size() != old;
}

/* Damped normal equations, scaled before accumulation. Rank-deficient
 * nonzero responses are regularized; a zero/nonfinite system is refused.
 * Scale the whole step to the trust bound instead of clipping components
 * independently. Output is unchanged on refusal. */
inline bool solve(const System &s, Step &out)
{
  if (!s.rows || s.rows > max_rows || !s.columns || s.columns > max_columns) {
    return false;
  }
  double scale = 0.0;
  for (std::size_t j = 0; j < s.columns; ++j) {
    if (!std::isfinite(s.limits[j]) || s.limits[j] <= 0.0) return false;
  }
  for (std::size_t i = 0; i < s.rows; ++i) {
    if (!std::isfinite(s.residual[i])) return false;
    for (std::size_t j = 0; j < s.columns; ++j) {
      const double v = s.jacobian[i][j];
      if (!std::isfinite(v)) return false;
      scale = std::max(scale, std::abs(v));
    }
  }
  if (!(scale > 0.0)) return false;
  std::array<Step, max_columns> a{};
  Step b{};
  double diagonal = 0.0;
  for (std::size_t i = 0; i < s.rows; ++i) {
    const double r = s.residual[i] / scale;
    if (!std::isfinite(r)) return false;
    for (std::size_t j = 0; j < s.columns; ++j) {
      const double v = s.jacobian[i][j] / scale;
      b[j] += v * r;
      for (std::size_t k = 0; k <= j; ++k) {
        a[j][k] += v * (s.jacobian[i][k] / scale);
      }
    }
  }
  for (std::size_t j = 0; j < s.columns; ++j) diagonal = std::max(diagonal, a[j][j]);
  if (!(diagonal > 0.0) || !std::isfinite(diagonal)) return false;
  const double damping = diagonal * 1.0e-8;
  for (std::size_t j = 0; j < s.columns; ++j) {
    if (!std::isfinite(b[j])) return false;
    a[j][j] += damping;
    for (std::size_t k = 0; k <= j; ++k) {
      double v = a[j][k];
      for (std::size_t l = 0; l < k; ++l) v -= a[j][l] * a[k][l];
      if (!std::isfinite(v)) return false;
      if (j == k) {
        if (!(v > 0.0)) return false;
        a[j][k] = std::sqrt(v);
      }
      else {
        a[j][k] = v / a[k][k];
      }
    }
  }
  Step x{};
  for (std::size_t j = 0; j < s.columns; ++j) {
    double v = b[j];
    for (std::size_t k = 0; k < j; ++k) v -= a[j][k] * x[k];
    x[j] = v / a[j][j];
  }
  for (std::size_t j = s.columns; j-- > 0;) {
    double v = x[j];
    for (std::size_t k = j + 1; k < s.columns; ++k) v -= a[k][j] * x[k];
    x[j] = v / a[j][j];
    if (!std::isfinite(x[j])) return false;
  }
  double factor = 1.0;
  for (std::size_t j = 0; j < s.columns; ++j) {
    if (std::abs(x[j]) > s.limits[j]) factor = std::min(factor, s.limits[j] / std::abs(x[j]));
  }
  bool changed = false;
  for (std::size_t j = 0; j < s.columns; ++j) {
    x[j] *= factor;
    if (!std::isfinite(x[j]) || std::abs(x[j]) > s.limits[j]) return false;
    changed |= x[j] != 0.0;
  }
  if (!changed) return false;
  out = x;
  return true;
}
/* Numerical nullspace of fixed-output response rows. Bounded by the
 * number of displacement components, independent of surface extent.
 * A fresh full oracle is still mandatory: linearization is approximate. */
struct Constraints {
  std::size_t columns = 0, rank = 0;
  std::array<Step,max_columns> basis{};

  bool project(Step &v) const
  {
    if (!columns || columns > max_columns || rank > columns) return false;
    for (int pass = 0; pass < 2; ++pass) {
      for (std::size_t k = 0; k < rank; ++k) {
        double dot = 0.0;
        for (std::size_t j = 0; j < columns; ++j) dot += v[j]*basis[k][j];
        for (std::size_t j = 0; j < columns; ++j) v[j] -= dot*basis[k][j];
      }
    }
    for (std::size_t j = 0; j < columns; ++j) {
      if (!std::isfinite(v[j])) return false;
    }
    return true;
  }

  bool add(Step row)
  {
    if (!columns || columns > max_columns || rank > columns) return false;
    double scale = 0.0;
    for (std::size_t j = 0; j < columns; ++j) {
      if (!std::isfinite(row[j])) return false;
      scale = std::max(scale,std::abs(row[j]));
    }
    if (scale == 0.0) return true;
    for (std::size_t j = 0; j < columns; ++j) row[j] /= scale;
    if (!project(row)) return false;
    double norm2 = 0.0;
    for (std::size_t j = 0; j < columns; ++j) norm2 += row[j]*row[j];
    if (norm2 <= 1.0e-20) return true;
    if (rank == columns) return false;
    for (std::size_t j = 0; j < columns; ++j) row[j] /= std::sqrt(norm2);
    basis[rank++] = row;
    return true;
  }
};

inline bool solve_constrained(const System &s,const Constraints &c,Step &out)
{
  if (s.columns != c.columns || !s.columns || s.columns > max_columns ||
      c.rank >= c.columns || !s.rows || s.rows > max_rows) return false;
  System projected = s;
  for (std::size_t i = 0; i < s.rows; ++i) {
    if (!c.project(projected.jacobian[i])) return false;
  }
  Step x{};
  if (!solve(projected,x) || !c.project(x)) return false;
  double factor = 1.0;
  for (std::size_t j = 0; j < s.columns; ++j) {
    if (std::abs(x[j]) > s.limits[j]) factor = std::min(factor,s.limits[j]/std::abs(x[j]));
  }
  bool changed = false;
  for (std::size_t j = 0; j < s.columns; ++j) {
    x[j] *= factor;
    if (!std::isfinite(x[j]) || std::abs(x[j]) > s.limits[j]) return false;
    changed |= x[j] != 0.0;
  }
  if (!changed) return false;
  out = x;
  return true;
}

/* RC2-C2/C3: sparse projected rows, small bounded dense factor.
 * No global component-size allocation. The cache is owned by a single
 * private proposal group. Exact structural/coefficient equality is
 * required; changed RHS/limits need not rebuild the factor. The existing
 * independent native oracle remains the only acceptance test. */
class SparseFactor {
  std::size_t rows_=0, columns_=0;
  std::vector<std::size_t> offsets_;
  std::vector<uint8_t> indices_;
  std::vector<double> values_;
  std::array<Step,max_columns> factor_{};
  double scale_=0.0;
  bool valid_=false;

 public:
  bool prepare(const System &s,const Constraints &c,bool &reused)
  {
    reused=false;
    if (!s.rows || s.rows>max_rows || !s.columns || s.columns>max_columns ||
        s.columns!=c.columns || c.rank>=c.columns) {
      valid_=false;
      return false;
    }
    std::vector<std::size_t> offsets{0};
    std::vector<uint8_t> indices;
    std::vector<double> values;
    double scale=0.0;
    for (std::size_t i=0;i<s.rows;++i) {
      Step row=s.jacobian[i];
      if (!c.project(row)) { valid_=false; return false; }
      for (std::size_t j=0;j<s.columns;++j) {
        const double v=row[j];
        if (!std::isfinite(v)) { valid_=false; return false; }
        if (v!=0.0) {
          indices.push_back(uint8_t(j));
          values.push_back(v);
          scale=std::max(scale,std::abs(v));
        }
      }
      offsets.push_back(values.size());
    }
    if (!(scale>0.0)) { valid_=false; return false; }
    if (valid_ && rows_==s.rows && columns_==s.columns &&
        offsets_==offsets && indices_==indices && values_==values) {
      reused=true;
      return true;
    }
    valid_=false;
    std::array<Step,max_columns> factor{};
    for (std::size_t i=0;i<s.rows;++i) {
      for (std::size_t j=offsets[i];j<offsets[i+1];++j) {
        const double v=values[j]/scale;
        for (std::size_t k=offsets[i];k<=j;++k)
          factor[indices[j]][indices[k]]+=v*(values[k]/scale);
      }
    }
    double diagonal=0.0;
    for (std::size_t j=0;j<s.columns;++j)
      diagonal=std::max(diagonal,factor[j][j]);
    if (!(diagonal>0.0) || !std::isfinite(diagonal)) return false;
    for (std::size_t j=0;j<s.columns;++j) {
      factor[j][j]+=diagonal*1.0e-8;
      for (std::size_t k=0;k<=j;++k) {
        double v=factor[j][k];
        for (std::size_t l=0;l<k;++l) v-=factor[j][l]*factor[k][l];
        if (!std::isfinite(v)) return false;
        if (j==k) {
          if (!(v>0.0)) return false;
          factor[j][k]=std::sqrt(v);
        }
        else factor[j][k]=v/factor[k][k];
      }
    }
    rows_=s.rows; columns_=s.columns; scale_=scale;
    offsets_=std::move(offsets); indices_=std::move(indices); values_=std::move(values);
    factor_=factor; valid_=true;
    return true;
  }

  std::size_t nonzeros() const { return valid_ ? values_.size() : 0; }

  /* prepare is deliberately part of this call: never solve a stale
   * factor with a caller-provided different projected matrix. */
  bool solve_proposal(const System &s,const Constraints &c,Step &out,bool &reused)
  {
    if (!prepare(s,c,reused)) return false;
    Step x{};
    for (std::size_t i=0;i<rows_;++i) {
      const double r=s.residual[i]/scale_;
      if (!std::isfinite(r)) return false;
      for (std::size_t j=offsets_[i];j<offsets_[i+1];++j)
        x[indices_[j]]+=(values_[j]/scale_)*r;
    }
    for (std::size_t j=0;j<columns_;++j) {
      for (std::size_t k=0;k<j;++k) x[j]-=factor_[j][k]*x[k];
      x[j]/=factor_[j][j];
    }
    for (std::size_t j=columns_;j-- >0;) {
      for (std::size_t k=j+1;k<columns_;++k) x[j]-=factor_[k][j]*x[k];
      x[j]/=factor_[j][j];
      if (!std::isfinite(x[j])) return false;
    }
    double factor=1.0;
    for (std::size_t j=0;j<columns_;++j) {
      if (!std::isfinite(s.limits[j]) || !(s.limits[j]>0.0)) return false;
      if (std::abs(x[j])>s.limits[j]) factor=std::min(factor,s.limits[j]/std::abs(x[j]));
    }
    for (std::size_t j=0;j<columns_;++j) x[j]*=factor;
    if (!c.project(x)) return false;
    factor=1.0;
    for (std::size_t j=0;j<columns_;++j)
      if (std::abs(x[j])>s.limits[j]) factor=std::min(factor,s.limits[j]/std::abs(x[j]));
    bool changed=false;
    for (std::size_t j=0;j<columns_;++j) {
      x[j]*=factor;
      if (!std::isfinite(x[j]) || std::abs(x[j])>s.limits[j]) return false;
      changed |= x[j]!=0.0;
    }
    if (!changed) return false;
    out=x;
    return true;
  }
};

/* Evaluate both proposed steps against the same measured matrix. This
 * ranks trials only; the native independent reconstruction decides. */
inline double predicted_error_squared(const System &s,const Step &step)
{
  if (!s.rows || s.rows>max_rows || !s.columns || s.columns>max_columns)
    return std::numeric_limits<double>::infinity();
  double sum=0.0;
  for (std::size_t i=0;i<s.rows;++i) {
    double residual=s.residual[i];
    for (std::size_t j=0;j<s.columns;++j) residual-=s.jacobian[i][j]*step[j];
    sum+=residual*residual;
  }
  return std::isfinite(sum)?sum:std::numeric_limits<double>::infinity();
}

/* Compare a continuous analytic response to a rounded finite difference.
 * This is measurement, not an acceptance tolerance. */
struct ResponseError {
  std::size_t samples=0;
  double max_abs=0.0, sum_squared=0.0, numeric_squared=0.0;
  bool valid=true;
  bool add(double analytic,double numeric)
  {
    if (!valid || !std::isfinite(analytic) || !std::isfinite(numeric)) return valid=false;
    const double error=analytic-numeric;
    const double next=sum_squared+error*error;
    const double norm=numeric_squared+numeric*numeric;
    if (!std::isfinite(next) || !std::isfinite(norm)) return valid=false;
    ++samples;
    max_abs=std::max(max_abs,std::abs(error));
    sum_squared=next;
    numeric_squared=norm;
    return true;
  }
};
}  // namespace blender::bke::multires_seam_solver
