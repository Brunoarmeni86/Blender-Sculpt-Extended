/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <array>

namespace blender::bke::xperf {
/* Strict interior only. Caller owns a quiescent position snapshot and
 * determines whether raw reconstruction is valid for this normal producer.
 * Compute the one-quad halo once; combine in native CCG order. */
constexpr int normal_tile_side = 16;
template<class Value, class Quad, class Combine, class Emit>
bool normal_tile(int side, int x, int y, int w, int h,
                 Quad quad, Combine combine, Emit emit)
{
  if (side < 5 || x < 2 || y < 2 || w <= 0 || h <= 0 ||
      w > normal_tile_side || h > normal_tile_side ||
      x > side - 2 - w || y > side - 2 - h) {
    return false;
  }
  constexpr int stride = normal_tile_side + 1;
  std::array<Value, stride * stride> scratch;
  for (int j = 0; j <= h; ++j) {
    for (int i = 0; i <= w; ++i) {
      scratch[j * stride + i] = quad(x + i - 1, y + j - 1);
    }
  }
  for (int j = 0; j < h; ++j) {
    for (int i = 0; i < w; ++i) {
      const int a = (j + 1) * stride + i + 1;
      emit(x+i, y+j, combine(scratch[a], scratch[a-1],
                            scratch[a-stride-1], scratch[a-stride]));
    }
  }
  return true;
}
} // namespace blender::bke::xperf
