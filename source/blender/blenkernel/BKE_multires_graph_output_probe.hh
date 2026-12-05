/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstdint>
#include <cstring>
namespace blender::bke::multires_journal {
/* Diagnostic only. Hash exact IEEE float words, not epsilon comparisons or
 * struct padding. A hash is never a certificate of native byte equality. */
template<typename Positions> uint64_t graph_coarse_position_hash(const Positions &positions)
{
  uint64_t h=1469598103934665603ULL;
  for (const auto &p:positions) {
    for (int axis=0;axis<3;++axis) {
      const float value=p[axis];
      uint32_t bits=0;
      static_assert(sizeof(bits)==sizeof(value));
      std::memcpy(&bits,&value,sizeof(bits));
      h=(h^bits)*1099511628211ULL;
    }
  }
  return h;
}
}
