/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace blender::bke::ang03_research {
using Bytes = uint64_t;

// Model inspired by Angelo 2.5.0's voxel remesh estimator. Calibration is
// supplied explicitly, not assumed portable. Not a guaranteed upper bound.
struct Calibration {
  Bytes fixed, per_vertex, per_triangle, extra_per_vertex, extra_fixed;
};
struct Estimate { Bytes vertices, peak; };
inline std::optional<Bytes> checked_ceil(long double n)
{
  const long double rounded = std::ceil(n);
  if (!std::isfinite(rounded) || rounded < 0 || rounded >= std::ldexp(1.0L, 64)) {
    return {};
  }
  return Bytes(rounded);
}
inline std::optional<Estimate> estimate(long double area, long double voxel,
                                       Bytes triangles, bool open, Calibration c)
{
  if (!std::isfinite(area) || area <= 0 || !std::isfinite(voxel) || voxel <= 0 ||
      !triangles || !c.per_vertex) return {};
  // Divide twice rather than square the input size in floating point.
  const auto vertices = checked_ceil((area / voxel / voxel) * (open ? 2 : 1));
  constexpr Bytes max_vertices = Bytes(INT32_MAX) * 3 / 16;
  if (!vertices || !*vertices || *vertices > max_vertices) return {};
  const long double peak = static_cast<long double>(c.fixed) + c.extra_fixed +
      static_cast<long double>(*vertices) * (static_cast<long double>(c.per_vertex) + c.extra_per_vertex) +
      static_cast<long double>(triangles) * c.per_triangle;
  const auto bytes = checked_ceil(peak);
  if (!bytes || !*bytes) return {};
  return Estimate{*vertices, *bytes};
}

// All counters are supplied by the platform adapter. Unknown is not free.
// A Windows caller must supply both available physical and commit headroom.
inline std::optional<Bytes> ceiling(Bytes physical_total, Bytes available_physical,
                                    std::optional<Bytes> commit_headroom, bool require_commit)
{
  if (!physical_total || !available_physical || available_physical > physical_total ||
      (require_commit && !commit_headroom)) return {};
  const Bytes reserve = std::max<Bytes>(Bytes(1) << 30,
                                        physical_total / 10 + (physical_total % 10 != 0));
  const Bytes available = commit_headroom ? std::min(available_physical, *commit_headroom) : available_physical;
  return available > reserve ? available - reserve : 0;
}

// One ledger per process/remesh domain, shared by every participating caller.
// Its lifetime must enclose all tickets. This tracks estimated obligations,
// not actual OS allocations. A fresh ceiling is required on each admission.
class Ledger {
  std::atomic<Bytes> reserved_{0};
 public:
  class Ticket {
    friend class Ledger;
    Ledger *owner_ = nullptr;
    Bytes bytes_ = 0;
    Ticket(Ledger &owner, Bytes bytes) : owner_(&owner), bytes_(bytes) {}
   public:
    Ticket() = default;
    Ticket(const Ticket &) = delete;
    Ticket &operator=(const Ticket &) = delete;
    Ticket(Ticket &&other) noexcept : owner_(std::exchange(other.owner_, nullptr)), bytes_(std::exchange(other.bytes_, 0)) {}
    Ticket &operator=(Ticket &&) = delete;
    ~Ticket() { if (owner_) owner_->reserved_.fetch_sub(bytes_); }
    explicit operator bool() const { return owner_ != nullptr; }
    Bytes bytes() const { return bytes_; }
  };
  Ledger() = default;
  Ledger(const Ledger &) = delete;
  Ledger &operator=(const Ledger &) = delete;
  Bytes reserved() const { return reserved_.load(); }
  Ticket reserve(Bytes need, Bytes fresh_ceiling)
  {
    if (!need || need > fresh_ceiling) return {};
    Bytes current = reserved_.load();
    do {
      if (current > fresh_ceiling - need) return {};
    } while (!reserved_.compare_exchange_weak(current, current + need));
    return Ticket(*this, need);
  }
};
} // namespace blender::bke::ang03_research
