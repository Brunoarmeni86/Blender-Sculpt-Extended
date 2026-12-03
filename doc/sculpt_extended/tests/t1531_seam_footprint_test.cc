/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_seam_footprint.hh"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <thread>

using namespace blender::bke::multires_journal;

int main()
{
  {
    SeamWrites writes;
    writes.note(5, false, false);
    assert(writes.empty());
  }
  {
    SeamWrites writes;
    writes.note(4, true, false);
    writes.note(9, false, true);
    writes.note(17, true, true);
    assert((writes.positions == std::vector<int>{4, 17}));
    assert((writes.masks == std::vector<int>{9, 17}));
  }
  {
    SeamWrites writes(2);
    writes.note(1, true, false);
    writes.note(1, true, false);
    writes.note(2, true, false);
    writes.note(3, false, true);
    assert(writes.position_overflow && !writes.mask_overflow);
    assert(writes.has_positions() && writes.positions.size() == 2);
    assert(writes.has_masks() && writes.masks.size() == 1);
  }
  {
    SeamWrites writes(0);
    writes.note(1, false, true);
    assert(writes.mask_overflow && writes.has_masks() && !writes.has_positions());
  }
  {
    SeamWrites writes;
    writes.note(-1, true, false);
    assert(writes.position_overflow && writes.has_positions());
    assert(writes.positions.empty());
  }
  {
    constexpr int area = 4225, grids = 6144;
    constexpr int64_t count = int64_t(area) * grids;
    assert(seam_sample_grid(0, grids, area, count) == 0);
    assert(seam_sample_grid(area - 1, grids, area, count) == 0);
    assert(seam_sample_grid(area, grids, area, count) == 1);
    assert(seam_sample_grid(count - 1, grids, area, count) == grids - 1);
    assert(seam_sample_grid(count, grids, area, count) == -1);
    assert(seam_sample_grid(-1, grids, area, count) == -1);
    assert(seam_sample_grid(0, grids, area, count - 1) == -1);
    assert(seam_sample_grid(0, grids, 0, count) == -1);
  }
  {
    SeamWrites writes;
    std::vector<std::thread> tasks;
    for (int t = 0; t < 4; ++t) {
      tasks.emplace_back([&, t]() {
        for (int j = 0; j < 256; ++j) {
          writes.note(t * 256 + j, true, (j % 2) == 0);
        }
      });
    }
    for (auto &task : tasks) {
      task.join();
    }
    assert(!writes.position_overflow && !writes.mask_overflow);
    assert(writes.positions.size() == 1024 && writes.masks.size() == 512);
    std::sort(writes.positions.begin(), writes.positions.end());
    for (int i = 0; i < 1024; ++i) {
      assert(writes.positions[i] == i);
    }
    for (const int index : writes.masks) {
      assert(index % 2 == 0);
    }
  }
  {
    /* The original brush touched node 0. A seam writes grid 2 owned by
     * node 3: it must not be dropped because it is outside that region. */
    const int owners[] = {0, 0, 3, 5};
    bool touched[6] = {};
    assert(seam_sample_nodes(std::vector<int>{0, 8, 9}, 4, 4, 16, 6,
                             [&](int g) { return owners[g]; },
                             [&](int n) { touched[n] = true; }));
    assert(touched[0] && touched[3] && !touched[5]);
  }
  {
    const int owners[] = {0, -1, 7};
    auto owner = [&](int g) { return owners[g]; };
    auto mark = [](int) {};
    assert(!seam_sample_nodes(std::vector<int>{4}, 3, 4, 12, 4, owner, mark));
    assert(!seam_sample_nodes(std::vector<int>{8}, 3, 4, 12, 4, owner, mark));
    assert(!seam_sample_nodes(std::vector<int>{12}, 3, 4, 12, 4, owner, mark));
  }
  std::puts("T1531_SEAM_FOOTPRINT_REFERENCE_PASS cases=9");
}
