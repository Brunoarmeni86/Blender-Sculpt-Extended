/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_correction_registry_stable01.hh"
#include "BKE_multires_weighted_low_stable01.hh"
#include "BKE_multires_tangent_low_stable01.hh"
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_master_write_observations.hh"

#include <cassert>
#include <iostream>

using namespace blender::bke::multires_corrections;

int main()
{
  using blender::bke::multires_owner::ObservedWriteEpoch;
  using blender::bke::multires_owner::WriteObservation;
  using blender::bke::multires_owner::WriteObservationState;
  using blender::bke::multires_owner::MasterWriteObservations;
  constexpr WriteObservation exhausted{std::numeric_limits<uint64_t>::max()};
  static_assert(exhausted.state() == WriteObservationState::Exhausted);
  static_assert(!exhausted.usable_private());
  static_assert(WriteObservation{}.state() == WriteObservationState::Unobserved);
  static_assert(WriteObservation{}.usable_private());
  ObservedWriteEpoch epoch;
  assert(epoch.snapshot().state() == WriteObservationState::Unobserved && epoch.read() == 0);
  epoch.advance();
  const auto first = epoch.snapshot();
  assert(first.state() == WriteObservationState::Observed && first.token == epoch.read());
  epoch.advance();
  assert(!(epoch.snapshot() == first) && epoch.read() > first.token);
  MasterWriteObservations master;
  const auto before_write = master.correction_observations();
  for (const auto &value : before_write) assert(value.state() == WriteObservationState::Unobserved);
  master.visibility.advance();
  assert(master.correction_observations() != before_write);
  const auto before_color = master.correction_observations();
  master.colors.advance();
  assert(master.correction_observations() == before_color);
  // Exhaustion injection in the standalone process only; restore global allocator
  // before the other isolated tests, never do this in Blender runtime.
  auto &generation = blender::bke::multires_journal::next_lifetime_generation;
  const auto saved_generation = generation.load();
  generation.store(std::numeric_limits<uint64_t>::max());
  epoch.advance();
  assert(epoch.read() == 0 && epoch.snapshot().state() == WriteObservationState::Exhausted);
  generation.store(saved_generation);
  epoch.advance();
  assert(epoch.snapshot().state() == WriteObservationState::Exhausted);

  Scope live;
  live.ticket = {11, 12, 13, 4, 1156, 81};
  live.stack_epoch = 14;
  live.cage_epoch = 15;
  Registry registry;
  Record payload{{21, 577, 63, Domain::Payload}, 31,
                 {0x3f800000u, 0x384a0c14u, 0}, {0x3f800000u, 0x384a0c13u, 0},
                 0x3f400000u};
  Record raw{{21, 580, 7, Domain::RawPosition}, 31,
             {0xbd52e862u, 0x37d6e653u, 0x3aee19f3u},
             {0xbd52e862u, 0x37d6e652u, 0x3aee19f3u}, 0x3f400000u};
  const std::vector<Record> input{raw, payload};
  const auto read = [&] { return live; };
  const auto verify = [](const Scope &, const std::vector<Record> &rows) {
    return rows.size() == 2 && rows[0].group == rows[1].group;
  };
  assert(registry.prepare(live, input, Registry::default_budget, verify, read) ==
         Result::Prepared);
  std::vector<Record> evidence;
  assert(registry.copy_evidence(live, evidence));
  assert(evidence.size() == 2 && evidence.front().key == payload.key);
  evidence[0].expected[0] = 0;
  assert(registry.copy_evidence(live, evidence) && evidence[0].expected == payload.expected);
  assert(registry.prepare(live, {payload, payload}, Registry::default_budget, verify, read) ==
         Result::Invalid);
  assert(registry.prepare(live, input, 1, verify, read) == Result::Budget);
  auto invalid = raw;
  invalid.proposed[0] = 0x7fc00000u;
  assert(registry.prepare(live, {payload, invalid}, Registry::default_budget, verify, read) ==
         Result::Invalid);
  assert(registry.prepare(live, {payload}, Registry::default_budget, verify, read) ==
         Result::Unverified);
  assert(registry.current(live) && registry.copy_evidence(live, evidence) && evidence.size() == 2);
  Scope other = live;
  ++other.ticket.owner;
  assert(!registry.current(other));
  other = live;
  ++other.ticket.view;
  assert(!registry.current(other));
  other = live;
  ++other.ticket.publication;
  assert(!registry.current(other));
  other = live;
  ++other.stack_epoch;
  assert(!registry.current(other));
  other = live;
  ++other.cage_epoch;
  assert(!registry.current(other));
  other = live;
  assert(other.revisions.notify(blender::bke::multires_changes::bit(Channel::Colors)));
  assert(registry.current(other));
  assert(other.revisions.notify(blender::bke::multires_changes::bit(Channel::Masks)));
  assert(!registry.current(other));
  const Scope before = live;
  const auto stale_verify = [&](const Scope &, const std::vector<Record> &) {
    ++live.stack_epoch;
    return true;
  };
  assert(registry.prepare(live, input, Registry::default_budget, stale_verify, read) ==
         Result::Stale);
  assert(!registry.current(live) && registry.current(before));
  const auto throwing_read = []() -> Scope { throw 1; };
  assert(registry.prepare(live, input, Registry::default_budget, verify, throwing_read) ==
         Result::Refused);
  assert(registry.prepare(live, input, Registry::default_budget, verify, read) ==
         Result::Prepared);
  // A level/layout change is refusal, not interpolation of fixed-state evidence.
  other = live;
  ++other.ticket.level;
  other.ticket.area = 289;
  assert(!registry.current(other));
  registry.invalidate();
  assert(!registry.copy_evidence(live, evidence));
  // Isolated pre-round low solver: one-ULP target, positive/negative weights.
  for (const float weight : {0.75f, -0.75f}) {
    const float limit = 1.0f, displacement = 0.00001f;
    const float target = std::nextafter(limit + displacement, 2.0f);
    float low;
    assert(solve_weighted_low(limit, displacement, target, weight, low));
    assert(same_float(weighted_low_sum(limit, displacement, low, weight), target));
    assert(same_float(weighted_low_sum(limit, displacement, low, 0.0f), limit + displacement));
  }
  float rejected;
  assert(!solve_weighted_low(1.0f, 0.0f, 2.0f, 5e-7f, rejected));
  // Two coupled raw readers share a tangent writer; tiny RHS must not
  // be discarded by a unit-scale regularization threshold.
  std::vector<float> low;
  assert(solve_tangent_low({{1.0, 0.5}, {0.5, 1.0}}, {1.0e-10, 2.0e-10}, low));
  assert(low.size() == 2);
  assert(std::abs(double(low[0]) + 0.5 * double(low[1]) - 1.0e-10) < 1e-16);
  assert(std::abs(0.5 * double(low[0]) + double(low[1]) - 2.0e-10) < 1e-16);
  assert(!solve_tangent_low({{0.0}}, {1.0e-10}, low));
  assert(!solve_tangent_low({{1.0}}, {0.0}, low));
  namespace storage = blender::bke::multires_layer_residual;
  assert(storage::identity_matches(7, "Old", 7, "Renamed"));
  assert(!storage::identity_matches(7, "Same", 8, "Same"));
  assert(!storage::identity_matches(7, "Same", 0, "Same"));
  assert(!storage::identity_matches(0, "Same", 7, "Same"));
  assert(storage::identity_matches(0, "Legacy", 0, "Legacy"));
  assert(!storage::identity_matches(0, "Legacy", 0, "Other"));
  assert(!storage::identity_matches(-1, "Same", -1, "Same"));
  const auto ids = storage::inspect_ids({0, 0, 7, 3}, 11);
  assert(ids.valid && ids.unassigned == 2 && storage::next_id(ids) == 12);
  assert(storage::next_id(storage::inspect_ids({9, 3}, 2)) == 10);
  assert(storage::next_id(storage::inspect_ids({3, 3}, 5)) == 0);
  assert(storage::next_id(storage::inspect_ids({-1}, 5)) == 0);
  assert(storage::next_id(storage::inspect_ids({}, std::numeric_limits<int>::max())) == 0);
  storage::Record residual{12, 577, 4, 63, {0, 0, 0}, {0x33800000u, 0, 0}};
  const auto resolve = [](const storage::Record &r) { return r.corner_id == 577; };
  assert(storage::validate_records({residual}, 12, 4, 81, resolve));
  assert(!storage::validate_records({residual, residual}, 12, 4, 81, resolve));
  assert(!storage::validate_records({residual}, 13, 4, 81, resolve));
  assert(!storage::validate_records({residual}, 12, 5, 289, resolve));
  residual.corner_id = 580;
  assert(!storage::validate_records({residual}, 12, 4, 81, resolve));
  residual.corner_id = 577;
  residual.low[0] = 0x7fc00000u;
  assert(!storage::validate_records({residual}, 12, 4, 81, resolve));
  std::cout << "Q06 registry / Q07 tangent low and storage contract PASS\n";
}
