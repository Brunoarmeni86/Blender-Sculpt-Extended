/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

/* T153.1: transient write footprint for a single explicitly scoped live CCG
 * averaging call. The caller waits for all tasks before reading the result.
 * This is a producer record, not the independent T153 baseline or authority
 * for regional publication. Overflow cannot be mistaken for an empty edit. */
namespace blender::bke::multires_journal {

inline bool seam_producer_enabled()
{
  static const bool enabled = []() {
    const char *v = std::getenv("BLENDER_MULTIRES_SEAM_PRODUCER_T1531");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

inline constexpr size_t seam_event_limit = size_t(1) << 20;

struct SeamWrites {
 private:
  std::mutex mutex_;
  size_t limit_;

  void append(std::vector<int> &ids, bool &overflow, int index)
  {
    if (overflow) {
      return;
    }
    if (index < 0 || ids.size() >= limit_) {
      overflow = true;
      return;
    }
    ids.push_back(index);
  }

 public:
  std::vector<int> positions, masks;
  bool position_overflow = false, mask_overflow = false;

  explicit SeamWrites(size_t limit = seam_event_limit) : limit_(limit) {}

  void note(int index, bool position_changed, bool mask_changed)
  {
    if (!position_changed && !mask_changed) {
      return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (position_changed) {
      append(positions, position_overflow, index);
    }
    if (mask_changed) {
      append(masks, mask_overflow, index);
    }
  }

  bool has_positions() const { return position_overflow || !positions.empty(); }
  bool has_masks() const { return mask_overflow || !masks.empty(); }
  bool empty() const { return !has_positions() && !has_masks(); }
};

inline int seam_sample_grid(int64_t index, int grids, int area, int64_t count)
{
  if (grids <= 0 || area <= 0 || count != int64_t(grids) * area ||
      index < 0 || index >= count) {
    return -1;
  }
  return int(index / area);
}

/* A destination can belong to a node outside the initial brush mask.
 * Mapping is independent of brush candidates; reject missing/invalid owners. */
template<typename Owner, typename Mark>
bool seam_sample_nodes(const std::vector<int> &ids,
                       int grids,
                       int area,
                       int64_t count,
                       int64_t nodes,
                       const Owner &owner,
                       const Mark &mark)
{
  for (const int sample : ids) {
    const int grid = seam_sample_grid(sample, grids, area, count);
    if (grid < 0) {
      return false;
    }
    const int node = owner(grid);
    if (node < 0 || node >= nodes) {
      return false;
    }
    mark(node);
  }
  return true;
}

}  // namespace blender::bke::multires_journal
