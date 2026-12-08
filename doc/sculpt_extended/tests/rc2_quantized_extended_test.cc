/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_seam_quantized_stable01.hh"

#include <cassert>
#include <iostream>
#include <set>

using blender::bke::multires_seam_solver::visit_quantized_extended_neighbors;
using Payload = std::array<float, 12>;

int main()
{
  Payload center;
  center.fill(1.0f);
  for (const auto columns : {6u, 9u, 12u}) {
    std::set<Payload> unique;
    assert(!visit_quantized_extended_neighbors(center, columns, 8192, [&](const auto &p) {
      assert(p != center && unique.insert(p).second);
      for (std::size_t i = columns; i < p.size(); ++i) assert(p[i] == center[i]);
      return false;
    }));
    const auto expected = columns == 6 ? 564u : columns == 9 ? 2004u : 4232u;
    assert(unique.size() == expected);
    std::cout << columns << " columns: " << unique.size() << " unique candidates\n";
  }
  std::size_t count = 0;
  assert(!visit_quantized_extended_neighbors(center, 12, 17, [&](const auto &) {
    ++count;
    return false;
  }));
  assert(count == 17);
  Payload corner = center;
  for (std::size_t i : {0u, 3u, 6u, 9u}) corner[i] = std::nextafter(1.0f, 2.0f);
  assert(visit_quantized_extended_neighbors(center, 12, 8192,
                                             [&](const auto &p) { return p == corner; }));
  Payload wide = center;
  for (int i = 0; i < 8; ++i) wide[0] = std::nextafter(wide[0], 2.0f);
  wide[1] = std::nextafter(wide[1], 0.0f);
  assert(visit_quantized_extended_neighbors(center, 6, 8192,
                                             [&](const auto &p) { return p == wide; }));
  Payload extreme = center;
  extreme[0] = std::numeric_limits<float>::max();
  assert(!visit_quantized_extended_neighbors(extreme, 12, 8192, [&](const auto &p) {
    for (float v : p) assert(std::isfinite(v));
    return false;
  }));
  assert(!visit_quantized_extended_neighbors(center, 13, 8192,
                                              [&](const auto &) { assert(false); return false; }));
  std::cout << "PASS\n";
}
