/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>

namespace blender::bke::multires_journal {
/* The caller supplies valid nested lattice sides (>=2). Match the native
 * floating-point expression and rounding at EACH promotion stage. */
inline int faceset_subdivision_source(int i, int old_side, int intermediate_side, int new_side)
{
  const auto nearest = [](int coordinate, int from_side, int to_side) {
    return int(std::round(float(coordinate) * float(from_side - 1) / float(to_side - 1)));
  };
  if (intermediate_side == old_side) {
    return nearest(i, old_side, new_side);
  }
  return nearest(nearest(i, intermediate_side, new_side), old_side, intermediate_side);
}
}  // namespace blender::bke::multires_journal
