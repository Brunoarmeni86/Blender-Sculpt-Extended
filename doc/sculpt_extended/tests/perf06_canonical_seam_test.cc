/* Standalone host test; does not execute Blender or OpenSubdiv. */
#include "BKE_multires_canonical_seam_perf06.hh"
#include <cassert>
#include <cstring>
using namespace blender::bke::multires_canonical_seam;
int main()
{
  // Forward stage 0 couples 0/1; stage 1 couples 1/2.
  // Target 2 needs raw 0,1,2 but not 3.
  Plan p(4);
  assert(p.target(2));
  auto empty = [](const auto &) { return true; };
  for (int i = 0; i < 4; ++i) assert(p.reverse_stage(empty));
  assert(p.reverse_stage([](const auto &add) { return add(Kind::Pair, {1, 2}); }));
  assert(p.reverse_stage([](const auto &add) { return add(Kind::Pair, {0, 1}); }));
  assert(p.raw_slots() == 3);
  assert(p.replay([](Slot id, Position &v) {
    assert(id != 3);
    v = {float(id * 2), 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return v.at(2)[0] == 2.5f; }));
  Plan overlap(4);
  assert(overlap.target(0));
  assert(!overlap.reverse_stage([](const auto &add) {
    return add(Kind::Pair, {0, 1}) && add(Kind::Pair, {1, 2});
  }));
  Plan outside(4);
  assert(!outside.target(4));
  Plan signed_zero(2);
  assert(signed_zero.target(0));
  for (int i = 0; i < 5; ++i) assert(signed_zero.reverse_stage(empty));
  assert(signed_zero.reverse_stage([](const auto &add) { return add(Kind::Pair, {0, 1}); }));
  assert(signed_zero.replay([](Slot, Position &v) {
    v = {-0.0f, 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return std::signbit(v.at(0)[0]); }));
}
