/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_master_write_observations.hh"
#include <thread>
#include <vector>
#include <cstdlib>
#include <cstdio>

using namespace blender::bke::multires_owner;
static void check(bool b) { if (!b) { std::abort(); } }

int main()
{
  check(master_generation_probe_enabled());
  MasterWriteObservations a, b;
  check(!a.grid_mask.read() && !a.base_mask.read() && !a.layout.read());
  a.before_grid_mask_write();
  const auto initial = a.grid_mask.read();
  check(initial && !a.base_mask.read() && !a.layout.read());
  a.before_grid_mask_write();
  check(a.grid_mask.read() > initial);
  b.before_grid_mask_write();
  check(b.grid_mask.read() > a.grid_mask.read());
  a.before_base_mask_write();
  check(a.base_mask.read() > b.grid_mask.read());
  const auto previous = a.grid_mask.read();
  a.before_layout_change();
  check(a.layout.read() > previous && a.grid_mask.read() > a.layout.read() &&
        a.base_mask.read() > a.grid_mask.read());
  const auto before = a.grid_mask.read();
  std::vector<std::thread> threads;
  for (int i=0; i<8; ++i) {
    threads.emplace_back([&] {
      for (int j=0; j<256; ++j) { a.before_grid_mask_write(); }
    });
  }
  for (auto &thread : threads) { thread.join(); }
  check(a.grid_mask.read() >= before+2048);
  check(b.base_mask.read()==0 && b.layout.read()==0);
  std::puts("T1539_MASTER_WRITE_OBSERVATIONS_PASS");
}
