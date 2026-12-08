/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_layer_residual_stable01.hh"

#include <cstdlib>
#include <iostream>

using namespace blender::bke::multires_layer_residual;

int main()
{
  constexpr int uid = 7, level = 4;
  constexpr uint32_t area = 81;
  const AxisRecord a{uid, 11, level, 10, {0x3f800000, 0, 0}, 0x33800000};
  const AxisRecord b{uid, 22, level, 11, {0x40000000, 0, 0}, 0xb3800000};
  const auto resolve = [&](const AxisRecord &r) {
    return (axis_key(r) == axis_key(a) && r.expected_high == a.expected_high) ||
           (axis_key(r) == axis_key(b) && r.expected_high == b.expected_high);
  };
  const auto valid = [&](const std::vector<AxisRecord> &records) {
    return validate_axis_records(records, uid, level, area, resolve);
  };
  const auto check = [](bool passed, const char *label) {
    if (!passed) {
      std::cerr << "FAIL " << label << '\n';
      std::exit(1);
    }
    std::cout << "PASS " << label << '\n';
  };
  check(valid({a, b}), "sorted positive and negative Axis");
  check(!valid({}), "empty");
  check(!valid({b, a}), "unsorted");
  check(!valid({a, a}), "duplicate");
  AxisRecord r = a;
  r.layer_uid = 0;
  check(!valid({r}), "unassigned");
  r = a; r.expected_high[0] ^= 1u;
  check(!valid({r}), "stale high");
  r = a; r.tangent_z = 0x80000000u;
  check(!valid({r}), "negative zero");
  r = a; r.tangent_z = 0x7f800000u;
  check(!valid({r}), "infinite");
  r = a; r.sample = 9;
  check(!validate_axis_records(std::vector<AxisRecord>{r}, uid, level, area,
                              [](const AxisRecord &) { return true; }), "edge independently of resolver");
  r = a; r.level = 3;
  check(!valid({r}), "wrong level");
  check(!validate_axis_records(std::vector<AxisRecord>{a}, uid, level, area - 1, resolve),
        "wrong area");
  r = a; r.expected_high[1] = 0x7fc00000u;
  check(!valid({r}), "nonfinite high");
}
