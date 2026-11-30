/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

namespace blender::bke::multires_orientation {

enum class Orientation { Incompatible, Unchanged, Reversed };

struct CornerNeighborhood {
  int id;
  int previous;
  int next;
  int face_size;
};

inline constexpr bool valid(const CornerNeighborhood c)
{
  return c.face_size >= 3 && c.id > 0 && c.previous > 0 && c.next > 0 &&
         c.id != c.previous && c.id != c.next && c.previous != c.next;
}

/* Local classification only. The caller must establish globally unique
 * identities and consistent orientation across the entire polygon. */
inline constexpr Orientation classify(const CornerNeighborhood old_corner,
                                      const CornerNeighborhood current)
{
  if (!valid(old_corner) || !valid(current) || old_corner.id != current.id ||
      old_corner.face_size != current.face_size) {
    return Orientation::Incompatible;
  }
  if (old_corner.previous == current.previous && old_corner.next == current.next) {
    return Orientation::Unchanged;
  }
  if (old_corner.previous == current.next && old_corner.next == current.previous) {
    return Orientation::Reversed;
  }
  return Orientation::Incompatible;
}

static_assert(classify({1, 2, 3, 4}, {1, 2, 3, 4}) == Orientation::Unchanged);
static_assert(classify({1, 2, 3, 4}, {1, 3, 2, 4}) == Orientation::Reversed);
static_assert(classify({1, 2, 3, 4}, {1, 3, 2, 3}) == Orientation::Incompatible);
static_assert(classify({1, 2, 3, 4}, {4, 3, 2, 4}) == Orientation::Incompatible);
static_assert(classify({1, 2, 2, 4}, {1, 2, 2, 4}) == Orientation::Incompatible);
static_assert(classify({1, 2, 3, 3}, {1, 3, 2, 3}) == Orientation::Reversed);

}  // namespace blender::bke::multires_orientation
