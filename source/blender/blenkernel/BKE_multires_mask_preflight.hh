/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace blender::bke::multires_mask_preflight {
/* Before acquiring a writable CustomData layer, validate the entire selected
 * source region. Signed zero is recorded for the exact-copy optimization.
 * This is only source preflight, not allocation/descriptor/Undo atomicity. */
template<typename Selected, typename SignedZero>
bool validate(const float *values, int64_t count, int grids, int side, int area,
              Selected selected, SignedZero signed_zero)
{
  if (grids < 0 || side < 2 || side > 4097 || area != int64_t(side)*side ||
      count != int64_t(grids)*area || count < 0 ||
      uint64_t(count) > std::numeric_limits<size_t>::max()/sizeof(float) ||
      (count && !values)) {
    return false;
  }
  for (int grid = 0; grid < grids; ++grid) {
    if (!selected(grid)) { continue; }
    bool has_negative_zero = false;
    const float *src = values + int64_t(grid)*area;
    for (int i = 0; i < area; ++i) {
      if (!std::isfinite(src[i])) { return false; }
      has_negative_zero |= src[i] == 0.0f && std::signbit(src[i]);
    }
    signed_zero(grid, has_negative_zero);
  }
  return true;
}
}  // namespace blender::bke::multires_mask_preflight
