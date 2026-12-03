/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <mutex>

namespace blender::bke::multires_journal {

/* D3: native diagnostic bridge. Reuses the coordinator's sorted shard
 * ownership principle without changing the existing baseline lifetime.
 * Every instrumented mutation of a grid takes the same lease. Original
 * capture still holds the metadata mutex; disjoint mutations do not.
 *
 * Native task dispatch/join must already guarantee a quiescent lifetime
 * for CCG layout, publication and unsupported writers. This class does
 * not establish that global lifetime contract or grant sparse authority.
 */
inline bool sparse_shadow_parallel_enabled()
{
  static const bool enabled = []() {
    const char *v = std::getenv("BLENDER_MULTIRES_SPARSE_PARALLEL_SHADOW_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

class SparseShadowLocks {
  static constexpr size_t shard_count = 64;
  std::array<std::mutex, shard_count> shards_;

  static size_t shard(int grid)
  {
    return static_cast<size_t>(grid) % shard_count;
  }

 public:
  class Lease {
    std::mutex &metadata_;
    bool enabled_, parallel_;
    std::unique_lock<std::mutex> serial_, first_, second_;

   public:
    Lease(SparseShadowLocks &locks,
          std::mutex &metadata,
          bool enabled,
          bool parallel,
          int grid_a,
          int grid_b)
        : metadata_(metadata), enabled_(enabled), parallel_(enabled && parallel)
    {
      if (!enabled_) {
        return;
      }
      if (!parallel_) {
        serial_ = std::unique_lock<std::mutex>(metadata_);
        return;
      }
      const size_t a = shard(grid_a), b = shard(grid_b);
      first_ = std::unique_lock<std::mutex>(locks.shards_[std::min(a, b)]);
      if (a != b) {
        second_ = std::unique_lock<std::mutex>(locks.shards_[std::max(a, b)]);
      }
    }

    /* Must execute before any position mutation, while destination leases
     * are held. No metadata-to-shard lock acquisition anywhere. Capture
     * refusal is sticky in storage, but shadow must not suppress the legacy
     * write. Caller is responsible for preserving the old arithmetic.
     */
    template<typename Capture> void capture(const Capture &capture)
    {
      if (!enabled_) {
        return;
      }
      if (parallel_) {
        std::lock_guard<std::mutex> lock(metadata_);
        capture();
      }
      else {
        capture();
      }
    }

    Lease(const Lease &) = delete;
    Lease &operator=(const Lease &) = delete;
  };
};
}  // namespace blender::bke::multires_journal
