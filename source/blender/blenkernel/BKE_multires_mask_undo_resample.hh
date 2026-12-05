/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>

namespace blender::bke::multires_journal {
/* Match the native mask snapshot's nearest-grid sampling exactly. Both
 * arrays must be disjoint, allocated at side*side, and sides in [2,4097].
 * This preserves logical samples on promotion, not the old allocation or
 * descriptor. Those require the separate representation-aware recovery. */
inline void resample_mask_undo_original(const float *source,
                                        int source_side,
                                        float *destination,
                                        int destination_side)
{
  for (int y=0;y<destination_side;++y) {
    const int sy=int(std::round(float(y)*float(source_side-1)/float(destination_side-1)));
    for (int x=0;x<destination_side;++x) {
      const int sx=int(std::round(float(x)*float(source_side-1)/float(destination_side-1)));
      destination[y*destination_side+x]=source[sy*source_side+sx];
    }
  }
}
}  // namespace blender::bke::multires_journal
