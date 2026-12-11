/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstddef>
#include <cstring>
#include <type_traits>
#include <vector>

namespace stable01_smooth {
struct PositionRange { size_t begin, end; }; // half-open
struct PositionUpload {
  bool full = false;
  size_t points = 0;
  std::vector<PositionRange> ranges;
};
/* The previous input is a valid mirror only outside the previous active IDs.
 * Scatter writes precisely those IDs. Always reupload them, regardless of
 * equality to the previous input. All other changes use exact byte equality.
 * Caller guarantees sorted, unique, in-range dirty IDs and finite points. */
template<class Point>
PositionUpload plan_position_upload(const std::vector<Point> &current,
                                    const std::vector<Point> &previous,
                                    const std::vector<int> &dirty,
                                    bool valid,
                                    bool force_full=false)
{
  static_assert(std::is_trivially_copyable<Point>::value);
  const size_t n=current.size();
  auto full=[n]() {
    PositionUpload p;
    p.full=true; p.points=n;
    if (n) p.ranges.push_back({0,n});
    return p;
  };
  if (!valid || force_full || previous.size()!=n) return full();
  PositionUpload p;
  size_t d=0;
  constexpr size_t max_ranges=64, merge_gap=16;
  for (size_t i=0;i<n;++i) {
    const bool was_active=d<dirty.size() && size_t(dirty[d])==i;
    if (was_active) ++d;
    if (!was_active && std::memcmp(&current[i],&previous[i],sizeof(Point))==0) continue;
    if (!p.ranges.empty() && i-p.ranges.back().end<=merge_gap) {
      p.points+=i+1-p.ranges.back().end;
      p.ranges.back().end=i+1;
    }
    else {
      if (p.ranges.size()==max_ranges) return full();
      p.ranges.push_back({i,i+1}); ++p.points;
    }
    // Avoid fragmented near-full transfers. This is a conservative policy,
    // not a measured platform-specific crossover.
    if (p.points>n-n/4) return full();
  }
  return p;
}
}
