/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

namespace blender::bke::multires_orientation {

enum class Orientation { Incompatible, Unchanged, Reversed };

/* Canonical numbering alone cannot establish a changed legacy storage order. */
inline constexpr bool legacy_remap_allowed(const bool persisted_binding,
                                           const bool explicit_old_order,
                                           const bool identity_verified)
{
  return persisted_binding || explicit_old_order || identity_verified;
}

static_assert(!legacy_remap_allowed(false, false, false));
static_assert(legacy_remap_allowed(false, false, true));
static_assert(legacy_remap_allowed(false, true, false));
static_assert(legacy_remap_allowed(false, true, true));
static_assert(legacy_remap_allowed(true, false, false));
static_assert(legacy_remap_allowed(true, false, true));
static_assert(legacy_remap_allowed(true, true, false));
static_assert(legacy_remap_allowed(true, true, true));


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

/* Inputs are paired by stable identity, in current polygon cyclic order.
 * Global uniqueness across polygons is a separate topology precondition. */
inline constexpr Orientation classify_polygon(const CornerNeighborhood *old_corners,
                                               const CornerNeighborhood *current,
                                               const int count)
{
  if (!old_corners || !current || count < 3) {
    return Orientation::Incompatible;
  }
  const Orientation orientation = classify(old_corners[0], current[0]);
  if (orientation == Orientation::Incompatible) {
    return orientation;
  }
  for (int i = 0; i < count; ++i) {
    const int prev = i == 0 ? count - 1 : i - 1;
    const int next = i == count - 1 ? 0 : i + 1;
    if (current[i].face_size != count ||
        current[i].previous != current[prev].id ||
        current[i].next != current[next].id ||
        classify(old_corners[i], current[i]) != orientation) {
      return Orientation::Incompatible;
    }
    for (int j = 0; j < i; ++j) {
      if (current[i].id == current[j].id) {
        return Orientation::Incompatible;
      }
    }
  }
  return orientation;
}

namespace polygon_contract {
constexpr CornerNeighborhood current[] = {{1, 3, 2, 3}, {2, 1, 3, 3}, {3, 2, 1, 3}};
constexpr CornerNeighborhood reversed[] = {{1, 2, 3, 3}, {2, 3, 1, 3}, {3, 1, 2, 3}};
constexpr CornerNeighborhood mixed[] = {{1, 2, 3, 3}, {2, 1, 3, 3}, {3, 1, 2, 3}};
static_assert(classify_polygon(current, current, 3) == Orientation::Unchanged);
static_assert(classify_polygon(reversed, current, 3) == Orientation::Reversed);
static_assert(classify_polygon(mixed, current, 3) == Orientation::Incompatible);
static_assert(classify_polygon(current, current, 2) == Orientation::Incompatible);
}  // namespace polygon_contract

}  // namespace blender::bke::multires_orientation
