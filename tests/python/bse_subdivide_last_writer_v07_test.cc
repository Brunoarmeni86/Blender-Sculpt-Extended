/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_subdivide_last_writer_v07.hh"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <random>

using namespace blender::multires_subdivide_last_writer_v07;
static bool equal_float(float a, float b)
{
  uint32_t x, y;
  std::memcpy(&x, &a, sizeof(x));
  std::memcpy(&y, &b, sizeof(y));
  return x == y;
}

int main()
{
  LastWriter table;
  std::mt19937 rng(1707);
  for (int iter = 0; iter < 200; ++iter) {
    const int n = 1 << (iter % 6);
    const int side = 2 * n + 1;
    std::vector<int> patches(n * n);
    std::iota(patches.begin(), patches.end(), 0);
    std::shuffle(patches.begin(), patches.end(), rng);
    std::vector<Sample> serial(side * side);
    assert(table.reset(side, 19));
    for (int face = 0; face < n * n; ++face) {
      const int patch = patches[face];
      const int rotation = int(rng() % 4);
      for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
          int x = i, y = j;
          for (int k = 0; k < rotation; ++k) {
            const int old_x = x;
            x = 2 - y;
            y = old_x;
          }
          x += 2 * (patch % n);
          y += 2 * (patch / n);
          float u = float(x) / (side - 1), v = float(y) / (side - 1);
          if (u == 0.0f && (face % 2)) u = -0.0f;
          const float pu = float(i) / 2, pv = float(j) / 2;
          serial[y * side + x] = {face, pu, pv, u, v};
          table.record(face, pu, pv, 19, u, v);
        }
      }
    }
    assert(table.complete());
    assert(table.visits() == std::size_t(n * n * 9));
    assert(table.samples().size() == serial.size());
    for (std::size_t i = 0; i < serial.size(); ++i) {
      const auto &a = serial[i], &b = table.samples()[i];
      assert(a.face == b.face && equal_float(a.ptex_u, b.ptex_u) &&
             equal_float(a.ptex_v, b.ptex_v) && equal_float(a.grid_u, b.grid_u) &&
             equal_float(a.grid_v, b.grid_v));
    }
  }
  assert(table.reset(3, 0));
  table.record(0, 0, 0, 0, 0, 0);
  assert(!table.complete()); // Missing coverage.
  table.record(1, 0, 0, 1, 0, 0);
  assert(!table.complete()); // Wrong grid.
  assert(table.reset(3, 0));
  table.record(0, 0, 0, 0, 0.1f, 0);
  assert(!table.complete()); // Off-lattice.
  assert(table.reset(3, 0));
  table.record(0, 0, 0, 0, std::numeric_limits<float>::quiet_NaN(), 0);
  assert(!table.complete());
  assert(!table.reset(130, 0));
  assert(!table.reset(3, -1));
}
