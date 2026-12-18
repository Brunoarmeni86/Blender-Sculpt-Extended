/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_global_frame_payload_v02.hh"
#include <cassert>
using namespace blender::bke::multires_global_frame_v02;
int main()
{
  using namespace blender::bke::multires_global_frame_v01;
  const auto initial = reserved_bytes.load();
  std::shared_ptr<const FramePayload> retained;
  {
    GridIdentity id{1, 2, 3, true};
    Frame frames[4]{};
    frames[0][0] = -0.0f;
    auto p = FramePayload::capture(1, 2, &id, frames);
    assert(p && p->covered() == 1 && p->area() == 4);
    assert(std::memcmp(p->frame(0, 0).data(), frames[0].data(), sizeof(Frame)) == 0);
    retained = p;
    frames[0][0] = 9.0f;
    assert(std::signbit(retained->frame(0, 0)[0]));
    frames[0][0] = std::numeric_limits<float>::infinity();
    assert(!FramePayload::capture(1, 2, &id, frames));
    assert(!FramePayload::capture(1, 0, &id, frames));
    assert(!FramePayload::capture(shadow_budget, 2, &id, frames));
    assert(!FramePayload::capture(1, 2, nullptr, frames));
    assert(reserved_bytes.load() == initial + retained->bytes());
  }
  assert(retained->identity(0).vertex == 3);
  retained.reset();
  assert(reserved_bytes.load() == initial);
}
