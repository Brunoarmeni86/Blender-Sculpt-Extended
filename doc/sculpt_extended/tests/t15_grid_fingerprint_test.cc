/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_grid_fingerprint.hh"
#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_grid_audit;

static Fingerprint one(float x)
{
  Fingerprint f;
  f.add(x, 2.0f, 3.0f);
  return f;
}

int main()
{
  {
    const auto a = one(1.0f);
    const auto b = one(1.0f);
    Summary s;
    s.observe(a, b, true);
    assert(s.comparable() && s.selected == 1 && s.selected_changed == 0);
  }
  {
    Summary s;
    s.observe(one(1.0f), one(2.0f), false);
    assert(s.comparable() && s.excluded == 1 && s.excluded_changed == 1);
  }
  {
    Summary s;
    s.observe(one(1.0f), one(2.0f), true);
    s.observe(one(1.0f), one(1.0f), false);
    assert(s.comparable() && s.selected_changed == 1 && s.excluded_changed == 0);
  }
  {
    Summary s;
    s.observe(one(0.0f), one(-0.0f), false);
    assert(s.comparable() && s.excluded_changed == 1);
  }
  {
    Fingerprint a, b;
    a.add(1, 2, 3);
    a.add(4, 5, 6);
    b.add(4, 5, 6);
    b.add(1, 2, 3);
    Summary s;
    s.observe(a, b, false);
    assert(s.comparable() && s.excluded_changed == 1);
  }
  {
    Summary s;
    s.observe(one(std::numeric_limits<float>::infinity()), one(1), true);
    assert(!s.comparable() && s.nonfinite_before == 1);
  }
  {
    Summary s;
    s.observe(one(1), one(std::numeric_limits<float>::quiet_NaN()), false);
    assert(!s.comparable() && s.nonfinite_after == 1);
  }
  {
    Summary s;
    Fingerprint b = one(1);
    b.add(2, 3, 4);
    s.observe(one(1), b, false);
    assert(!s.comparable() && !s.valid);
  }
  {
    Summary s;
    s.observe(Fingerprint{}, Fingerprint{}, true);
    assert(!s.comparable());
  }
  std::puts("T15_GRID_FINGERPRINT_REFERENCE_PASS cases=9");
}
