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
static_assert(index(Domain::Points, 3, 1, 2, multires_orientation::Orientation::Reversed) == 7);
static_assert(index(Domain::Cells, 3, 1, 2, multires_orientation::Orientation::Reversed) == 6);
static_assert(stride(Domain::Cells, 0) == 0);
}  // namespace blender::bke::multires_domain
