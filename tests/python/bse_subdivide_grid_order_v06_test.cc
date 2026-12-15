/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone C++17 test; no Blender or OpenSubdiv dependency. Compile with
 * -I source/blender/blenkernel/intern and run. */
#include "multires_subdivide_grid_order_v06.hh"
#include <algorithm>
#include <cassert>
#include <random>
#include <vector>

using blender::multires_subdivide_grid_order_v06::GridOrder;

int main()
{
  GridOrder order;
  assert(!order.ready());
  const int face_grids[] = {2, 0, 2, 1, 0, 2};
  assert(order.build(face_grids, 6, 4));
  assert((order.offsets == std::vector<int>{0, 2, 3, 6, 6}));
  assert((order.faces == std::vector<int>{1, 4, 3, 0, 2, 5}));
  const auto saved = order.faces;
  const int invalid[] = {0, 4};
  assert(!order.build(invalid, 2, 4));
  assert(order.faces == saved);
  assert(!order.build(nullptr, 1, 4));
  assert(!order.build(nullptr, 0, -1));
  assert(order.build(nullptr, 0, 0));
  assert(order.ready() && order.offsets.size() == 1 && order.faces.empty());

  std::mt19937 rng(4242);
  for (int iteration = 0; iteration < 200; ++iteration) {
    const int grids = 1 + int(rng() % 128);
    const int count = int(rng() % 2048);
    std::vector<int> input(count);
    for (int &g : input) {
      g = int(rng() % unsigned(grids));
    }
    assert(order.build(input.data(), input.size(), grids));
    std::vector<int> visits(count, 0);
    std::vector<int> expected(grids, -1);
    for (int f = 0; f < count; ++f) {
      expected[input[f]] = f;
    }
    for (int g = 0; g < grids; ++g) {
      int previous = -1;
      for (int i = order.offsets[g]; i < order.offsets[g + 1]; ++i) {
        const int f = order.faces[i];
        assert(f > previous && input[f] == g);
        ++visits[f];
        previous = f;
      }
      assert(previous == expected[g]); /* Same final writer as serial. */
    }
    assert(std::all_of(visits.begin(), visits.end(), [](int n) { return n == 1; }));
  }
}
