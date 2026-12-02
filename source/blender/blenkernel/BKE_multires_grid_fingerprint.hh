/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

/* T15 shadow: fingerprint changes are evidence of storage changes, not
 * numerical errors or proof of bitwise equality. No publication authority. */
namespace blender::bke::multires_grid_audit {

struct Fingerprint {
  uint64_t hash = UINT64_C(14695981039346656037);
  uint64_t nonfinite = 0;
  uint64_t samples = 0;

  void add(float x, float y, float z)
  {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    const float components[3] = {x, y, z};
    ++samples;
    nonfinite += !(std::isfinite(x) && std::isfinite(y) && std::isfinite(z));
    for (const float v : components) {
      uint32_t bits;
      std::memcpy(&bits, &v, sizeof(bits));
      /* Explicit byte order; independent of host endianness. */
      for (int shift = 0; shift < 32; shift += 8) {
        hash ^= (bits >> shift) & UINT32_C(255);
        hash *= UINT64_C(1099511628211);
      }
    }
  }
};

struct Summary {
  uint64_t selected = 0, excluded = 0;
  uint64_t selected_changed = 0, excluded_changed = 0;
  uint64_t nonfinite_before = 0, nonfinite_after = 0;
  bool valid = true;

  void observe(const Fingerprint &before, const Fingerprint &after, bool candidate)
  {
    if (!before.samples || before.samples != after.samples) {
      valid = false;
      return;
    }
    nonfinite_before += before.nonfinite;
    nonfinite_after += after.nonfinite;
    const bool changed = before.hash != after.hash;
    if (candidate) {
      ++selected;
      selected_changed += changed;
    }
    else {
      ++excluded;
      excluded_changed += changed;
    }
  }

  bool comparable() const
  {
    return valid && selected + excluded > 0 && !nonfinite_before && !nonfinite_after;
  }
};

}  // namespace blender::bke::multires_grid_audit
