/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>

namespace blender::bke::multires_seam_solver {

/* Additional candidates only: preserve the legacy neighborhood and its order.
 * No write authority, tolerance, or acceptance policy is granted here.
 * A caller-owned budget counts finite proposals across rounded centers. */
template<std::size_t N, typename Visit>
bool visit_quantized_extended_neighbors(const std::array<float, N> &center,
                                         std::size_t columns,
                                         std::size_t budget,
                                         Visit visit)
{
  if (!columns || columns > N || columns > 12 || !budget) {
    return false;
  }
  std::array<std::array<float, 17>, N> adjacent{};
  const float infinity = std::numeric_limits<float>::infinity();
  for (std::size_t i = 0; i < columns; ++i) {
    if (!std::isfinite(center[i])) {
      return false;
    }
    adjacent[i][8] = center[i];
    for (int step = 1; step <= 8; ++step) {
      adjacent[i][8 - step] = std::nextafter(adjacent[i][9 - step], -infinity);
      adjacent[i][8 + step] = std::nextafter(adjacent[i][7 + step], infinity);
    }
  }
  const auto offer = [&](const auto &candidate) {
    if (!budget) {
      return false;
    }
    for (std::size_t i = 0; i < columns; ++i) {
      if (!std::isfinite(candidate[i])) {
        return false;
      }
    }
    --budget;
    return visit(candidate);
  };
  const auto pairs = [&](int radius) {
    const std::array<int, 4> moves{-radius, -1, 1, radius};
    for (std::size_t i = 0; i < columns && budget; ++i) {
      for (std::size_t j = i + 1; j < columns && budget; ++j) {
        for (int a : moves) {
          for (int b : moves) {
            if (std::abs(a) == 1 && std::abs(b) == 1) {
              continue;
            }
            auto candidate = center;
            candidate[i] = adjacent[i][8 + a];
            candidate[j] = adjacent[j][8 + b];
            if (offer(candidate)) {
              return true;
            }
          }
        }
      }
    }
    return false;
  };
  if (pairs(2)) {
    return true;
  }
  /* The legacy wide-group lane visits only one/two-axis moves. At a corner,
   * include coherent three-axis moves and all sign patterns of the same
   * coordinate across four writers, without a 3^12 enumeration. */
  if (columns > 6) {
    for (std::size_t i = 0; i < columns && budget; ++i) {
      for (std::size_t j = i + 1; j < columns && budget; ++j) {
        for (std::size_t k = j + 1; k < columns && budget; ++k) {
          for (unsigned signs = 0; signs < 8; ++signs) {
            auto candidate = center;
            candidate[i] = adjacent[i][(signs & 1) ? 9 : 7];
            candidate[j] = adjacent[j][(signs & 2) ? 9 : 7];
            candidate[k] = adjacent[k][(signs & 4) ? 9 : 7];
            if (offer(candidate)) {
              return true;
            }
          }
        }
      }
    }
  }
  if (columns == 12) {
    for (std::size_t axis = 0; axis < 3 && budget; ++axis) {
      for (unsigned signs = 0; signs < 16; ++signs) {
        auto candidate = center;
        for (unsigned writer = 0; writer < 4; ++writer) {
          const std::size_t i = 3 * writer + axis;
          candidate[i] = adjacent[i][(signs & (1u << writer)) ? 9 : 7];
        }
        if (offer(candidate)) {
          return true;
        }
      }
    }
  }
  for (int radius : {4, 8}) {
    for (std::size_t i = 0; i < columns && budget; ++i) {
      for (int sign : {-1, 1}) {
        auto candidate = center;
        candidate[i] = adjacent[i][8 + sign * radius];
        if (offer(candidate)) {
          return true;
        }
      }
    }
    if (pairs(radius)) {
      return true;
    }
  }
  return false;
}

}  // namespace blender::bke::multires_seam_solver
