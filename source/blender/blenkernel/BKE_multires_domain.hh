/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_corner_orientation.hh"

namespace blender::bke::multires_domain {
enum class Domain { Points, Cells };
inline constexpr int side(const int level)
{
  return level >= 1 && level <= 13 ? (1 << (level - 1)) + 1 : 0;
}
inline constexpr int stride(const Domain domain, const int level)
{
  const int s = side(level);
  if (!s) { return 0; }
  switch (domain) {
    case Domain::Points: return s;
    case Domain::Cells: return s - 1;
  }
  return 0;
}
inline constexpr int index(const Domain domain, const int level, int x, int y,
                           const multires_orientation::Orientation orientation)
{
  const int n = stride(domain, level);
  if (x < 0 || y < 0 || x >= n || y >= n) { return -1; }
  switch (orientation) {
    case multires_orientation::Orientation::Unchanged: return y * n + x;
    case multires_orientation::Orientation::Reversed: return x * n + y;
    default: return -1;
  }
}
/* Exact point projection between nested CCG levels. Cells use a footprint,
 * not this point address. Reject non-dyadic or out-of-range coordinates. */
inline constexpr int point_projection_stride(const int low, const int high)
{
  if (low < 2 || high < low || high > 4097 ||
      ((low - 1) & (low - 2)) || ((high - 1) & (high - 2))) {
    return 0;
  }
  return (high - 1) / (low - 1);
}
inline constexpr int projected_point_index(const int low, const int high,
                                           const int x, const int y)
{
  const int ratio = point_projection_stride(low, high);
  return ratio && x >= 0 && y >= 0 && x < low && y < low ?
             y * ratio * high + x * ratio : -1;
}
static_assert(projected_point_index(3, 5, 2, 1) == 14);
static_assert(projected_point_index(3, 5, 1, 2) == 22);
static_assert(projected_point_index(2, 4097, 1, 1) == 4097 * 4097 - 1);
static_assert(projected_point_index(4, 7, 1, 1) == -1);
static_assert(projected_point_index(5, 3, 0, 0) == -1);
/* Native sparse color grids have either zero metadata or the reserved
 * owner-level sample count (polypaint_stage_master). The null payload
 * remains authoritative for allocation, never the reserved count. */
inline constexpr bool color_descriptor_valid(const int owner_level,
                                             const int grid_level,
                                             const int samples,
                                             const bool materialized)
{
  const int n = side(owner_level);
  if (!n) {
    return false;
  }
  return materialized ? grid_level == owner_level && samples == n * n :
                        (samples == 0 && (grid_level == 0 || grid_level == owner_level)) ||
                            (grid_level == owner_level && samples == n * n);
}
static_assert(color_descriptor_valid(7, 0, 0, false));
static_assert(!color_descriptor_valid(7, 7, 0, true));
static_assert(!color_descriptor_valid(14, 0, 0, false));
static_assert(index(Domain::Points, 3, 1, 2, multires_orientation::Orientation::Reversed) == 7);
static_assert(index(Domain::Cells, 3, 1, 2, multires_orientation::Orientation::Reversed) == 6);
static_assert(stride(Domain::Cells, 0) == 0);
}  // namespace blender::bke::multires_domain
