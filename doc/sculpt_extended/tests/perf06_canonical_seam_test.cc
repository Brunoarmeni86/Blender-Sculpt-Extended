/* Standalone host test; does not execute Blender or OpenSubdiv. */
#include "BKE_multires_canonical_seam_perf06.hh"
#include <cstdlib>
#include <cstring>
using namespace blender::bke::multires_canonical_seam;
#define CHECK(x) do { if (!(x)) std::abort(); } while (false)
int main()
{
  // Forward stage 0 couples 0/1; stage 1 couples 1/2.
  // Target 2 needs raw 0,1,2 but not 3.
  Plan p(4);
  CHECK(p.target(2));
  std::vector<Slot> raw_members;
  CHECK(!p.raw_members(raw_members));
  auto empty = [](const auto &) { return true; };
  for (int i = 0; i < 4; ++i) CHECK(p.reverse_stage(empty));
  CHECK(p.reverse_stage([](const auto &add) { return add(Kind::Pair, {1, 2}); }));
  CHECK(p.reverse_stage([](const auto &add) { return add(Kind::Pair, {0, 1}); }));
  CHECK(p.raw_slots() == 3);
  CHECK(p.raw_members(raw_members));
  CHECK(raw_members == (std::vector<Slot>{0,1,2}));
  CHECK(p.replay([](Slot id, Position &v) {
    CHECK(id != 3);
    v = {float(id * 2), 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return v.at(2)[0] == 2.5f; }));
  Plan overlap(4);
  CHECK(overlap.target(0));
  CHECK(!overlap.reverse_stage([](const auto &add) {
    return add(Kind::Pair, {0, 1}) && add(Kind::Pair, {1, 2});
  }));
  CHECK(!overlap.raw_members(raw_members));
  Plan outside(4);
  CHECK(!outside.target(4));
  Plan signed_zero(2);
  CHECK(signed_zero.target(0));
  for (int i = 0; i < 5; ++i) CHECK(signed_zero.reverse_stage(empty));
  CHECK(signed_zero.reverse_stage([](const auto &add) { return add(Kind::Pair, {0, 1}); }));
  CHECK(signed_zero.replay([](Slot, Position &v) {
    v = {-0.0f, 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return std::signbit(v.at(0)[0]); }));
  Plan duplicate(2);
  CHECK(duplicate.target(0));
  CHECK(!duplicate.target(0));
  Plan accumulated(2);
  CHECK(accumulated.target(0));
  for (int i = 0; i < 5; ++i) CHECK(accumulated.reverse_stage(empty));
  CHECK(accumulated.reverse_stage([](const auto &add) {
    return add(Kind::Accumulate, {0, 1});
  }));
  CHECK(accumulated.replay([](Slot, Position &v) {
    v = {-0.0f, 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return !std::signbit(v.at(0)[0]); }));
  CHECK(!accumulated.replay([](Slot, Position &v) {
    v = {INFINITY, 0.0f, 0.0f};
    return true;
  }, [](const auto &) { return true; }));
  const auto lookup = [](int stage, Slot slot, Group &g) {
    if (stage == 0 && slot <= 1) {
      g = {Kind::Pair, {0, 1}};
    }
    else if (stage == 1 && (slot == 1 || slot == 2)) {
      g = {Kind::Pair, {1, 2}};
    }
    return true;
  };
  std::unordered_set<Slot> changed{0};
  CHECK(Plan::forward_closure(4, changed, lookup));
  CHECK(changed == (std::unordered_set<Slot>{0, 1, 2}));
  Plan local(4);
  CHECK(local.target(2));
  for (int stage = 5; stage >= 0; --stage) CHECK(local.reverse_stage_local(stage, lookup));
  CHECK(local.raw_slots() == 3);
  CHECK(local.replay([](Slot id, Position &v) {
    v = {float(id * 2), 0.0f, 0.0f};
    return true;
  }, [](const auto &v) { return v.at(2)[0] == 2.5f; }));
  Plan asymmetric(2);
  CHECK(asymmetric.target(0));
  CHECK(!asymmetric.reverse_stage_local(0, [](int, Slot id, Group &g) {
    if (id == 0) g = {Kind::Pair, {0, 1}};
    return true;
  }));
  Plan wide(1ULL << 34);
  CHECK(wide.target(1ULL << 33));
  for (int i = 0; i < 6; ++i) CHECK(wide.reverse_stage(empty));
  CHECK(wide.replay([](Slot id, Position &v) {
    v = {1.0f, 0.0f, 0.0f};
    return id == (1ULL << 33);
  }, [](const auto &v) { return v.at(1ULL << 33)[0] == 1.0f; }));
}
