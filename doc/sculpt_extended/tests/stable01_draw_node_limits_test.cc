/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_draw_node_limits.hh"
#include <cassert>
#include <cstdio>
using blender::draw::pbvh::node_limits::full_display;
int main()
{
  static_assert(full_display(4, 3, false).vertices == 36);
  static_assert(full_display(4, 3, true).vertices == 64);
  static_assert(full_display(4, 3, true).triangle_indices == 96);
  static_assert(full_display(4, 3, true).line_indices == 96);
  static_assert(full_display(0, 3, false).representable());
  static_assert(!full_display(-1, 3, false).valid);
  static_assert(!full_display(1, 0, false).valid);
  static_assert(!full_display(1, INT64_MAX, true).valid);
  static_assert(!full_display(INT64_MAX, 129, true).valid);
  constexpr auto ordinary = full_display(18028, 129, true);
  static_assert(ordinary.valid && ordinary.representable());
  constexpr auto huge = full_display(std::numeric_limits<int>::max() / (129*129), 129, true);
  static_assert(huge.valid && !huge.representable());
  static_assert(huge.vertices > uint64_t(std::numeric_limits<int>::max()));
  static_assert(huge.triangle_indices > uint64_t(std::numeric_limits<uint32_t>::max()));
  std::puts("STABLE01 DRAW NODE LIMITS PASS");
}
