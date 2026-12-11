/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_fp32_low_shadow.hh"
#include <cassert>
#include <iostream>

using namespace blender::bke::multires_fp32_compensated;
using V = std::array<float, 3>;
int main()
{
  assert(shadow_environment_ok());
  LowBuildShadow audit;
  const V zero{}, base{1.0f, -0.0f, 0.0f};
  const V high{1.0f, 0.0f, 0.0f};
  LowPointShadow empty;
  audit.observe(empty, base, zero, high);
  LowPointShadow point;
  point.add_response(V{1, 0, 0}, 0x1p-24f);
  point.add_response(V{1, 0, 0}, 0x1p-25f);
  const V expected{std::nextafter(1.0f, 2.0f), 0.0f, 0.0f};
  audit.observe(point, base, zero, expected);
  audit.observe(point, base, zero, high);
  LowPointShadow refused;
  refused.add_response(V{0x1p-60f,0,0}, 0x1p-60f);
  audit.observe(refused, base, zero, high);
  audit.invalid_reference();
  audit.observe(empty, base, zero, V{std::numeric_limits<float>::quiet_NaN(),0,0});
  assert(audit.visited.load() == 6 && audit.active.load() == 3);
  assert(audit.terms.load() == 5 && audit.exact.load() == 1 &&
         audit.mismatch.load() == 1 && audit.refused.load() == 1 &&
         audit.invalid.load() == 2);
  std::cout << "FP32_LOW_SHADOW_COUNTERS PASS\n";
}
