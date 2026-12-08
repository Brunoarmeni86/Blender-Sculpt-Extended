/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_correction_registry_stable01.hh"

#include <cassert>
#include <iostream>

using namespace blender::bke::multires_corrections;

int main()
{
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
  registry.invalidate();
  assert(!registry.copy_evidence(live, evidence));
  std::cout << "Q06 registry contract PASS\n";
}
