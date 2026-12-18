/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_global_frame_identity_v02.hh"
#include "opensubdiv_converter_capi.hh"
#include <vector>

namespace blender::bke::multires_global_frame_v02 {
/* Shadow-only producer for stable, partial-topology mesh converters.
 * Caller must serialize access to converter scratch storage. */
inline std::unique_ptr<const GeometryIdentity> capture_converter(
    TopologySettings settings, const OpenSubdiv_Converter &c)
{
  using namespace multires_global_frame_v01;
  if (!c.specifiesFullTopology || c.specifiesFullTopology(&c) ||
      !c.getSchemeType || !c.getVtxBoundaryInterpolation ||
      !c.getFVarLinearInterpolation || !c.getNumVertices ||
      !c.getNumEdges || !c.getFaceVertices || !c.getEdgeVertices ||
      !c.getEdgeSharpness || !c.isInfiniteSharpVertex || !c.getNumUVLayers) {
    return {};
  }
  try {
    constexpr size_t limit = shadow_budget / (4 * sizeof(uint32_t));
    std::vector<uint32_t> words;
    auto put = [&](uint32_t v) {
      if (words.size() >= limit) { throw std::bad_alloc(); }
      words.push_back(v);
    };
    auto scalar = [&](float v) {
      if (!std::isfinite(v)) { throw std::bad_alloc(); }
      uint32_t bits;
      static_assert(sizeof(bits) == sizeof(v));
      std::memcpy(&bits, &v, sizeof(bits));
      put(bits);
    };
    auto index = [&](int v, int count) {
      if (v < 0 || v >= count) { throw std::bad_alloc(); }
      put(uint32_t(v));
    };
    const int nv = c.getNumVertices(&c), ne = c.getNumEdges(&c);
    const auto nf = c.faces.size();
    if (nv <= 0 || ne < 0 || nf <= 0 ||
        size_t(nv) > limit || size_t(ne) > limit || size_t(nf) > limit) {
      return {};
    }
    put(1); /* Stream version. */
    put(uint32_t(c.getSchemeType(&c)));
    put(uint32_t(c.getVtxBoundaryInterpolation(&c)));
    put(uint32_t(c.getFVarLinearInterpolation(&c)));
    put(nv); put(ne); put(uint32_t(nf));
    std::vector<int> corners;
    for (int f = 0; f < nf; ++f) {
      const auto n = c.faces[f].size();
      if (n < 3 || size_t(n) > limit - words.size()) { return {}; }
      put(uint32_t(n));
      corners.resize(n);
      c.getFaceVertices(&c, f, corners.data());
      for (int v : corners) { index(v, nv); }
    }
    for (int e = 0; e < ne; ++e) {
      int vertices[2];
      c.getEdgeVertices(&c, e, vertices);
      index(vertices[0], nv); index(vertices[1], nv);
      scalar(c.getEdgeSharpness(&c, e));
    }
    for (int v = 0; v < nv; ++v) {
      const bool infinite = c.isInfiniteSharpVertex(&c, v);
      put(infinite);
      scalar(!infinite && c.getVertexSharpness ? c.getVertexSharpness(&c, v) : 0.0f);
    }
    const int layers = c.getNumUVLayers(&c);
    if (layers < 0 || size_t(layers) > limit ||
        (layers && (!c.precalcUVLayer || !c.finishUVLayer ||
                    !c.getNumUVCoordinates || !c.getFaceCornerUVIndex))) {
      return {};
    }
    put(layers);
    for (int l = 0; l < layers; ++l) {
      c.precalcUVLayer(&c, l);
      struct Finish {
        const OpenSubdiv_Converter &c;
        ~Finish() { c.finishUVLayer(&c); }
      } finish{c};
      const int count = c.getNumUVCoordinates(&c);
      if (count <= 0) { return {}; }
      put(count);
      for (int f = 0; f < nf; ++f) {
        for (int k = 0; k < c.faces[f].size(); ++k) {
          index(c.getFaceCornerUVIndex(&c, f, k), count);
        }
      }
    }
    return GeometryIdentity::capture(settings, words.data(), words.size());
  }
  catch (...) { return {}; }
}
}  // namespace blender::bke::multires_global_frame_v02
