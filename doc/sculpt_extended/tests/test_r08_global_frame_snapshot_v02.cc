/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_global_frame_snapshot_v02.hh"
#include <cassert>
int main()
{
  using namespace blender::bke::multires_global_frame_v02;
  using namespace blender::bke::multires_global_frame_v01;
  float a[] = {0, 1, 2};
  auto x = CageSnapshot::capture(a, 1);
  auto y = CageSnapshot::capture(a, 1);
  assert(x && y && x->exact_match(*y));
  a[0] = -0.0f;
  auto z = CageSnapshot::capture(a, 1);
  assert(z && !x->exact_match(*z));
  a[0] = std::numeric_limits<float>::infinity();
  const auto used = reserved_bytes.load();
  assert(!CageSnapshot::capture(a, 1));
  assert(reserved_bytes.load() == used);
  assert(!CageSnapshot::capture(a, shadow_budget));
  x.reset(); y.reset(); z.reset();
  assert(reserved_bytes.load() == 0);
}
