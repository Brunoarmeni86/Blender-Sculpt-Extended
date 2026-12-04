/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_shape_key_support.hh"
#include <cassert>
#include <random>
#include <vector>

using blender::bke::multires_layers::shape_support::build;

int main()
{
  std::mt19937 rng(1139);
  for (int trial = 0; trial < 400; ++trial) {
    const int n = 1 + int(rng() % 120);
    const int v = 1 + int(rng() % 90);
    std::vector<std::vector<int>> faces(n), incidence(v);
    std::vector<int> affected;
    for (int f = 0; f < n; ++f) {
      const int corners = 3 + int(rng() % 4);
      for (int j = 0; j < corners; ++j) {
        const int vert = int(rng() % v);
        faces[f].push_back(vert);
        incidence[vert].push_back(f);
      }
    }
    for (int i = 0; i < v; ++i) {
      if (rng() % 8 == 0) {
        affected.push_back(i);
      }
    }
    auto incident = [&](int vert, const auto &visit) {
      for (int f : incidence[vert]) visit(f);
    };
    auto neighbors = [&](int f, const auto &visit) {
      for (int vert : faces[f]) incident(vert, visit);
    };
    auto irregular = [&](int f) {
      if (faces[f].size() != 4) return true;
      for (int vert : faces[f]) if (incidence[vert].size() != 4) return true;
      return false;
    };
    auto expand = [&](const std::vector<bool> &source) {
      auto out = source;
      for (int f = 0; f < n; ++f) {
        if (source[f]) neighbors(f, [&](int g) { out[g] = true; });
      }
      return out;
    };
    auto count = [](const std::vector<bool> &bits) {
      return int(std::count(bits.begin(), bits.end(), true));
    };
    std::vector<bool> direct(n, false);
    for (int vert : affected) incident(vert, [&](int f) { direct[f] = true; });
    const auto ring1 = expand(direct);
    const auto legacy = expand(ring1);
    std::vector<bool> irregular_faces(n, false);
    for (int f = 0; f < n; ++f) irregular_faces[f] = ring1[f] && irregular(f);
    const auto halo = expand(irregular_faces);
    for (int mode = 0; mode < 3; ++mode) {
      auto expected = mode == 2 ? legacy : ring1;
      if (mode == 0) for (int f = 0; f < n; ++f) expected[f] = expected[f] || halo[f];
      std::vector<int> ordered;
      for (int f = 0; f < n; ++f) if (expected[f]) ordered.push_back(f);
      for (bool trace : {false, true}) {
        const auto actual = build(n, affected, incident, neighbors, irregular, mode, trace);
        assert(actual.faces == ordered);
        assert(actual.direct == count(direct));
        assert(actual.ring1 == count(ring1));
        assert(actual.irregular == (mode == 0 ? count(irregular_faces) : 0));
        assert(actual.legacy == (trace ? count(legacy) : 0));
      }
    }
  }
  /* Sparse disconnected topology: never visit the untouched face population. */
  const std::vector<int> affected{0};
  int visits = 0;
  auto incident = [](int v, const auto &visit) { visit(v); };
  auto neighbors = [&](int f, const auto &visit) { ++visits; visit(f); };
  auto irregular = [](int) { return false; };
  const auto sparse = build(1000000, affected, incident, neighbors, irregular, 0, false);
  assert(sparse.faces == affected && visits == 1);
}
