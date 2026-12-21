/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <utility>

#include "DNA_meshdata_types.h"
#include "multires_shared_page_v00.hh"

namespace blender::bke::multires_layers::resident_high {

/* M05-V02 bridge for a native High descriptor and its explicitly associated
 * compact token. This does not attach tokens to live layer storage yet.
 *
 * The caller owns descriptor lifetime and serializes token acquisition and
 * mutable use. MDisps::disps is a borrowed mirror once a token is present,
 * never an additional owning allocation. Hidden and CD_MDISPS base storage
 * are outside this contract. Do not copy/free managed MDisps as raw owners. */
/* Legacy exclusive-owner operations. These must never receive a managed
 * descriptor (its disps pointer is then borrowed). Keeping the raw paths
 * explicit allows call sites to be migrated before sharing is admitted. */
inline void legacy_release(MDisps &grid)
{
  MEM_delete(grid.disps);
  grid.disps = nullptr;
}

inline void legacy_publish_missing(MDisps &grid, float (*&staged)[3])
{
  BLI_assert(grid.disps == nullptr);
  grid.disps = std::exchange(staged, nullptr);
}

inline void legacy_exchange(MDisps &a, MDisps &b)
{
  std::swap(a.disps, b.disps);
}

/* Remapping transfers both allocations and descriptor metadata. */
inline void legacy_transfer_descriptor(MDisps &dst, MDisps &src)
{
  BLI_assert(&dst != &src && dst.disps == nullptr && dst.hidden == nullptr);
  dst = src;
  src = {};
}

inline bool layout_valid(const MDisps &grid)
{
  return grid.level > 0 && SharedDisplacementPage::valid_size(grid.totdisp);
}

inline bool matches(const MDisps &grid, const SharedDisplacementPage &owner)
{
  return layout_valid(grid) && grid.disps == owner.data() &&
         (!grid.disps || owner.size() == grid.totdisp);
}

inline void mirror(MDisps &grid, const SharedDisplacementPage &owner)
{
  /* DNA has a mutable pointer field. Its mutability is governed by the
   * owning sidecar and the external write boundary, not by this address. */
  grid.disps = const_cast<float (*)[3]>(owner.data());
}

/* Explicit transition from a proven exclusive typed MEM allocation.
 * Never call with a borrowed descriptor, a shallow copy or foreign allocator. */
inline bool adopt_exclusive(MDisps &grid, SharedDisplacementPage &owner)
{
  if (!layout_valid(grid) || owner.data()) {
    return false;
  }
  if (!grid.disps) {
    return true;
  }
  if (!owner.adopt(grid.disps, grid.totdisp)) {
    return false;
  }
  mirror(grid, owner);
  return true;
}

/* Source must already be managed (or sparse); destination must be empty and
 * have independent descriptor storage. Hidden/level/count are not copied. */
inline bool share_into(const MDisps &src,
                       const SharedDisplacementPage &src_owner,
                       MDisps &dst,
                       SharedDisplacementPage &dst_owner)
{
  if (&src == &dst || &src_owner == &dst_owner || !matches(src, src_owner) ||
      !matches(dst, dst_owner) || dst.disps || src.level != dst.level ||
      src.totdisp != dst.totdisp) {
    return false;
  }
  dst_owner = src_owner;
  mirror(dst, dst_owner);
  return true;
}

/* Single-grid compatibility path. Multi-grid transactions must stage all
 * necessary detaches before publishing any pointer. */
inline float (*ensure_mutable(MDisps &grid, SharedDisplacementPage &owner))[3]
{
  if (!matches(grid, owner) || !grid.disps) {
    return nullptr;
  }
  auto *data = owner.ensure_mutable();
  if (data) {
    mirror(grid, owner);
  }
  return data;
}

/* Publication of a completed independent replacement, or explicit sparse
 * removal. The previous owner remains live only while another token pins it.
 * The caller must finish its native invalidation before calling this. */
inline bool replace_prepared(MDisps &grid,
                             SharedDisplacementPage &owner,
                             SharedDisplacementPage &&candidate)
{
  if (&owner == &candidate || !matches(grid, owner) ||
      (candidate.data() && (candidate.size() != grid.totdisp || !candidate.is_exclusive()))) {
    return false;
  }
  owner.swap(candidate);
  mirror(grid, owner);
  candidate = {};
  return true;
}

inline bool exchange(MDisps &a,
                     SharedDisplacementPage &a_owner,
                     MDisps &b,
                     SharedDisplacementPage &b_owner)
{
  if (&a == &b || &a_owner == &b_owner || !matches(a, a_owner) ||
      !matches(b, b_owner) || a.level != b.level || a.totdisp != b.totdisp) {
    return false;
  }
  a_owner.swap(b_owner);
  mirror(a, a_owner);
  mirror(b, b_owner);
  return true;
}

/* Refuse unmanaged non-null payloads rather than guessing ownership. */
inline bool release(MDisps &grid, SharedDisplacementPage &owner)
{
  return replace_prepared(grid, owner, SharedDisplacementPage{});
}

}  // namespace blender::bke::multires_layers::resident_high
