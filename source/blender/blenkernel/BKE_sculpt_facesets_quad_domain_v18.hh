/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

namespace blender::bke::facesets_quad_v18 {

/* A live CCG quad owns a half-open rectangle of retained quad cells.
 * This is a face-domain address, not a point sample or a triangle ID.
 * CCG levels 1..8 use sides 2..129. L0 polygons are separate adapters. */
struct QuadFootprint {
  int x = 0, y = 0, span = 0;
  constexpr bool valid() const { return span > 0; }
};

inline constexpr bool supported_side(const int side)
{
  return side >= 2 && side <= 129 && ((side - 1) & (side - 2)) == 0;
}

inline constexpr QuadFootprint footprint(const int live_side, const int master_side,
                                         const int x, const int y)
{
  if (!supported_side(live_side) || !supported_side(master_side) ||
      live_side > master_side || x < 0 || y < 0 ||
      x >= live_side - 1 || y >= live_side - 1) {
    return {};
  }
  const int span = (master_side - 1) / (live_side - 1);
  return {x * span, y * span, span};
}

/* Read-only legacy point-master preview. Lower-coordinate tie convention,
 * matching the old V06C experiment. Not a data migration or an authoritative
 * quad category; outer point samples and mixed regions require a later policy. */
inline constexpr int legacy_sample_index(const int live_side, const int master_side,
                                         const int x, const int y)
{
  const QuadFootprint q = footprint(live_side, master_side, x, y);
  return q.valid() ? (q.y + q.span / 2) * master_side + q.x + q.span / 2 : -1;
}

}  // namespace blender::bke::facesets_quad_v18
