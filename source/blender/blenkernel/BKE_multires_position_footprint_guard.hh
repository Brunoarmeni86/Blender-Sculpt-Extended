/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>

namespace blender::bke::multires_journal {

/* E2-01: decide whether the two exact-position journal buffers may be
 * lazily initialized or appended to. Nonempty incompatible evidence is
 * never discarded by a writer. This is a dimension guard, not a proof of
 * completeness or identity, and must run under the journal mutex.
 */
enum class FootprintMerge { Append, Initialize, PreserveInvalid };

constexpr FootprintMerge position_footprint_merge(
    int64_t grid_count, int64_t sample_count, int64_t area,
    int64_t grid_flags, int64_t sample_flags, int64_t ids, bool invalid)
{
  if (invalid || grid_count <= 0 || area <= 0 || sample_count <= 0 ||
      sample_count / area != grid_count || sample_count % area != 0 ||
      grid_flags < 0 || sample_flags < 0 || ids < 0 || ids > grid_count) {
    return FootprintMerge::PreserveInvalid;
  }
  /* Only an entirely empty journal may be initialized. A single missing
   * buffer can hide evidence in the other one even when the ID list is empty. */
  if (grid_flags == 0 && sample_flags == 0 && ids == 0) {
    return FootprintMerge::Initialize;
  }
  return grid_flags == grid_count && sample_flags == sample_count ?
             FootprintMerge::Append : FootprintMerge::PreserveInvalid;
}

}  // namespace blender::bke::multires_journal
