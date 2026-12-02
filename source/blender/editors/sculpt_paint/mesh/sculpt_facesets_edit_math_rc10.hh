/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include "../../../blenkernel/BKE_sculpt_facesets_shared_edit.hh"
/* One synchronous boundary step. No cascade within the operation; IDs are categorical.
 * Shrink chooses the lowest positive neighboring group, independent of iteration order. */
inline int facesets_rc10_boundary_id(const int current, const int active, const bool grow,
                                    const int *neighbors, const int count)
{
  int replacement = current;
  for (int i = 0; i < count; i++) {
    const int id = neighbors[i];
    if (grow && current != active && id == active) { return active; }
    if (!grow && current == active && id > 0 && id != active &&
        (replacement == active || id < replacement)) { replacement = id; }
  }
  return replacement;
}

/* Binary majority smoothing of the active region only. Hidden samples
 * are excluded by the caller. Ties retain the current category; when
 * eroding, select the most common positive other ID, then the lowest ID.
 * No interpolation, geometry edits, or cascading within a pass. */
inline int facesets_v17_smooth_id(const int current, const int active,
                                 const int *neighbors, const int count)
{
  if (current <= 0 || active <= 0) { return current; }
  int yes = 0, no = 0;
  for (int i = 0; i < count; ++i) {
    if (neighbors[i] == active) { ++yes; }
    else if (neighbors[i] > 0) { ++no; }
  }
  if (current != active) { return yes > no ? active : current; }
  if (no <= yes) { return current; }
  int winner = current, best = 0;
  for (int i = 0; i < count; ++i) {
    const int id = neighbors[i];
    if (id <= 0 || id == active) { continue; }
    int votes = 0;
    for (int j = 0; j < count; ++j) { votes += neighbors[j] == id; }
    if (votes > best || (votes == best && id < winner)) {
      best = votes;
      winner = id;
    }
  }
  return winner;
}

/* Pixel-only interaction mapping. Dragging back reduces the pending amount;
 * no category changes are published until the release is confirmed. */
inline int facesets_t09_drag_steps(const int origin, const int current)
{
  const long long delta = static_cast<long long>(current) - origin;
  const long long distance = delta < 0 ? -delta : delta;
  return int(std::min(16LL, distance / 12));
}

/* Aligned coarse lattice, nearest sample with ties toward the larger index.
 * Only the original source category may be rewritten in its footprint. */
inline int facesets_t09_lift_index(const int x, const int y, const int side, const int stride)
{
  return blender::bke::facesets_shared::nearest_point_owner(x, y, side, stride);
}

inline int facesets_t09_lift_id(const int fine, const int source, const int target)
{
  return blender::bke::facesets_shared::replace_matching(fine, source, target);
}
