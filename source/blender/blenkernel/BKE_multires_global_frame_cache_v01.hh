/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>

namespace blender::bke::multires_global_frame_v01 {

/* Shadow-only, independent screening allowance. Do not treat this as the
 * production layer-cache budget or enable authoritative cached evaluation. */
inline constexpr size_t shadow_budget = 8 * 1024 * 1024;
inline std::atomic<size_t> reserved_bytes{0};

struct Revision {
  uint64_t epoch = 0;
  bool ready = false;
  void invalidate()
  {
    ready = false;
    if (epoch != std::numeric_limits<uint64_t>::max()) {
      ++epoch;
    }
  }
  void refined()
  {
    ready = epoch != 0 && epoch != std::numeric_limits<uint64_t>::max();
  }
};

struct Key {
  const void *owner;
  const void *evaluator;
  uint64_t epoch;
  int level, side, grids;
  bool operator==(const Key &b) const
  {
    return owner == b.owner && evaluator == b.evaluator && epoch == b.epoch &&
           level == b.level && side == b.side && grids == b.grids;
  }
};

struct GridIdentity {
  int ptex, corner, vertex;
  bool quad;
  bool operator==(const GridIdentity &b) const
  {
    return ptex == b.ptex && corner == b.corner && vertex == b.vertex && quad == b.quad;
  }
};

/* Store components explicitly, never a pointer to evaluator or grid memory.
 * Three limit-position components and nine inverse tangent components. */
using Frame = std::array<float, 12>;

inline size_t capacity(const Key &key, size_t budget, size_t overhead)
{
  if (!key.owner || !key.evaluator || key.epoch == 0 ||
      key.epoch == std::numeric_limits<uint64_t>::max() || key.side < 2 ||
      key.level < 1 || key.level > 13 || key.grids <= 0 || budget <= overhead)
  {
    return 0;
  }
  const size_t side = size_t(key.side);
  const size_t available = budget - overhead;
  if (side > available / sizeof(Frame) / side) {
    return 0;
  }
  const size_t frame_bytes = side * side * sizeof(Frame);
  if (frame_bytes > available || available - frame_bytes < sizeof(GridIdentity)) {
    return 0;
  }
  return std::min(size_t(key.grids), available / (frame_bytes + sizeof(GridIdentity)));
}

class Cache {
  size_t charge_ = 0;
  std::unique_ptr<GridIdentity[]> identities_;
  std::unique_ptr<Frame[]> frames_;

  explicit Cache(const Key &key, size_t covered, size_t charge)
      : charge_(charge), key(key), covered(covered)
  {
  }

 public:
  const Key key;
  const size_t covered;
  Cache(const Cache &) = delete;
  Cache &operator=(const Cache &) = delete;
  ~Cache()
  {
    frames_.reset();
    identities_.reset();
    reserved_bytes.fetch_sub(charge_, std::memory_order_relaxed);
  }
  size_t bytes() const { return charge_; }
  size_t area() const { return size_t(key.side) * size_t(key.side); }
  GridIdentity &identity(size_t grid) { return identities_[grid]; }
  const GridIdentity &identity(size_t grid) const { return identities_[grid]; }
  Frame &frame(size_t grid, size_t sample) { return frames_[grid * area() + sample]; }
  const Frame &frame(size_t grid, size_t sample) const { return frames_[grid * area() + sample]; }

  static std::shared_ptr<Cache> create(const Key &key)
  {
    size_t used = reserved_bytes.load(std::memory_order_relaxed);
    while (used < shadow_budget) {
      const size_t covered = capacity(key, shadow_budget - used, sizeof(Cache));
      if (!covered) {
        return {};
      }
      const size_t area = size_t(key.side) * size_t(key.side);
      const size_t charge = sizeof(Cache) + covered * (area * sizeof(Frame) + sizeof(GridIdentity));
      if (!reserved_bytes.compare_exchange_weak(used, used + charge, std::memory_order_relaxed)) {
        continue;
      }
      // Reserve before allocating. A failed allocation never consumes the lease.
      std::unique_ptr<Cache> cache;
      try {
        cache.reset(new Cache(key, covered, charge));
      }
      catch (...) {
        reserved_bytes.fetch_sub(charge, std::memory_order_relaxed);
        throw;
      }
      cache->identities_ = std::make_unique<GridIdentity[]>(covered);
      cache->frames_ = std::make_unique<Frame[]>(covered * area);
      return std::shared_ptr<Cache>(std::move(cache));
    }
    return {};
  }
};

}  // namespace blender::bke::multires_global_frame_v01
