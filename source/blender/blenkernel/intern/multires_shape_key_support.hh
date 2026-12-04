/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <vector>

namespace blender::bke::multires_layers::shape_support {

struct Result {
  std::vector<int> faces;
  int direct = 0;
  int ring1 = 0;
  int irregular = 0;
  int legacy = 0;
};

/* Worklists visit only reached faces. All inputs are current topology, not a
 * persistent cache. Caller supplies valid face indices from mesh adjacency. */
template<typename Vertices, typename Incident, typename Neighbors, typename Irregular>
Result build(int faces_num,
             const Vertices &affected,
             Incident incident,
             Neighbors neighbors,
             Irregular irregular,
             int mode,
             bool diagnostics)
{
  Result result;
  std::vector<bool> seen(faces_num, false);
  auto add = [&](int face) {
    if (!seen[face]) {
      seen[face] = true;
      result.faces.push_back(face);
    }
  };
  for (int vert : affected) {
    incident(vert, add);
  }
  result.direct = int(result.faces.size());
  for (int i = 0; i < result.direct; ++i) {
    const int face = result.faces[i];
    neighbors(face, add);
  }
  result.ring1 = int(result.faces.size());
  if (mode == 2) {
    for (int i = 0; i < result.ring1; ++i) {
      const int face = result.faces[i];
      neighbors(face, add);
    }
  }
  else if (mode == 0) {
    for (int i = 0; i < result.ring1; ++i) {
      const int face = result.faces[i];
      if (irregular(face)) {
        ++result.irregular;
        neighbors(face, add);
      }
    }
  }
  if (diagnostics) {
    /* Only the count of legacy two-ring support is needed. The current
     * result is a subset of it, and its first ring remains the prefix. */
    std::vector<bool> legacy_seen(faces_num, false);
    auto legacy_add = [&](int face) {
      if (!legacy_seen[face]) {
        legacy_seen[face] = true;
        ++result.legacy;
      }
    };
    for (int i = 0; i < result.ring1; ++i) {
      const int face = result.faces[i];
      legacy_add(face);
      neighbors(face, legacy_add);
    }
  }
  std::sort(result.faces.begin(), result.faces.end());
  return result;
}

}  // namespace blender::bke::multires_layers::shape_support
