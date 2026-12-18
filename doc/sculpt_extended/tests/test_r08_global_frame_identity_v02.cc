/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_global_frame_identity_v02.hh"
#include <cassert>
using namespace blender::bke::multires_global_frame_v02;
int main()
{
  using namespace blender::bke::multires_global_frame_v01;
  const auto initial = reserved_bytes.load();
  GeometrySettings s{false, true, true, 3, 1, 2, 4, 9};
  uint32_t words[]{1, 2, 3, 0x80000000u};
  {
    auto a = GeometryIdentity::capture(s, words, 4);
    auto b = GeometryIdentity::capture(s, words, 4);
    assert(a && b && a->exact_match(*b));
    words[3] = 0;
    auto c = GeometryIdentity::capture(s, words, 4);
    assert(c && !a->exact_match(*c));
    s.creases = false;
    auto d = GeometryIdentity::capture(s, words, 4);
    assert(d && !c->exact_match(*d));
    assert(!GeometryIdentity::capture(s, nullptr, 4));
    assert(!GeometryIdentity::capture(s, words, shadow_budget));
  }
  assert(reserved_bytes.load() == initial);
}
