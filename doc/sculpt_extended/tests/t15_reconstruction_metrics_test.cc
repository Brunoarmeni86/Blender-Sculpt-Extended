/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_reconstruction_audit.hh"
#include <array>
#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_reconstruction_audit;
using Point = std::array<float, 3>;

int main()
{
  const Point zero{0, 0, 0};
  {
    Metrics m;
    assert(!m.comparable() && std::isnan(m.rms()));
    m.add(zero, zero);
    assert(m.comparable() && m.samples == 1 && m.bit_changed == 0 && m.maximum() == 0);
  }
  {
    Metrics m;
    m.add(zero, Point{3, 4, 0});
    m.add(zero, zero);
    assert(m.maximum() == 5 && std::abs(m.rms() - std::sqrt(12.5)) < 1e-12);
  }
  {
    Metrics m;
    m.add(zero, Point{-0.0f, 0, 0});
    assert(m.bit_changed == 1 && m.rms() == 0);
  }
  {
    Metrics m;
    m.add(zero, Point{std::numeric_limits<float>::infinity(), 0, 0});
    assert(m.nonfinite == 1 && !m.comparable() && std::isnan(m.maximum()));
  }
  {
    Metrics m;
    m.add(Point{std::numeric_limits<float>::quiet_NaN(), 0, 0}, zero);
    assert(m.nonfinite == 1 && !m.comparable());
  }
  {
    Partition p;
    p.get(true, false).add(zero, Point{1, 0, 0});
    p.get(true, true).add(zero, Point{2, 0, 0});
    p.get(false, false).add(zero, Point{3, 0, 0});
    p.get(false, true).add(zero, Point{4, 0, 0});
    assert(p.selected_interior.maximum() == 1);
    assert(p.selected_boundary.maximum() == 2);
    assert(p.excluded_interior.maximum() == 3);
    assert(p.excluded_boundary.maximum() == 4);
  }
  {
    Metrics m;
    const float large = std::numeric_limits<float>::max();
    m.add(Point{-large, 0, 0}, Point{large, 0, 0});
    assert(m.comparable() && std::isfinite(m.maximum()) && m.maximum() > double(large));
  }
  std::puts("T15_RECONSTRUCTION_METRICS_REFERENCE_PASS cases=7");
}
