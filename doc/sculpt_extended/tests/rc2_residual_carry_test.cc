/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_layer_residual_stable01.hh"

#include <cstdlib>
#include <iostream>
#include <map>

namespace storage = blender::bke::multires_layer_residual;
using namespace storage;

static void check(bool passed, const char *label)
{
  if (!passed) {
    std::cerr << "FAIL " << label << '\n';
    std::exit(1);
  }
  std::cout << "PASS " << label << '\n';
}

int main()
{
  constexpr int uid = 7, level = 4;
  constexpr uint32_t area = 81;
  const Record a{uid, 11, level, 2, {0x3f800000, 0, 0}, {0x33800000, 0, 0}};
  const Record b{uid, 22, level, 8, {0x40000000, 0, 0}, {0, 0x33800000, 0}};
  Record next_a = a;
  next_a.expected_high[0] = 0x3f800001;
  next_a.low[0] = 0x33000000;
  const Record c{uid, 33, level, 4, {0, 0, 0}, {0, 0, 0x33800000}};
  using Payload = std::map<ResidualKey, Bits>;
  const Payload old_high{{record_key(a), a.expected_high}, {record_key(b), b.expected_high}};
  const Payload new_high{{record_key(next_a), next_a.expected_high},
                         {record_key(b), b.expected_high}, {record_key(c), c.expected_high}};
  const auto resolver = [](const Payload &p, const Record &r) {
    const auto it = p.find(record_key(r));
    return it != p.end() && it->second == r.expected_high;
  };
  const auto old_resolve = [&](const Record &r) { return resolver(old_high, r); };
  const auto new_resolve = [&](const Record &r) { return resolver(new_high, r); };
  const std::vector<Record> prior{a, b};
  const std::vector<ResidualKey> affected{record_key(a), record_key(c)};
  const std::vector<ResidualEdit> edits{{a, next_a}, {std::nullopt, c}};
  std::vector<Record> output;
  check(reconcile_records(prior, affected, edits, uid, level, area,
                          old_resolve, new_resolve, output) && output.size() == 3 &&
        same_record(output[0], next_a) && same_record(output[1], b) && same_record(output[2], c),
        "commit 1 replace/add/retain");
  const auto committed = output;
  check(reconcile_records(committed, {record_key(next_a)}, {{next_a, std::nullopt}},
                          uid, level, area, new_resolve, new_resolve, output) &&
        output.size() == 2 && same_record(output[0], b) && same_record(output[1], c),
        "commit 2 explicit revoke and retain");
  const auto intact = [&]() {
    return output.size() == 2 && same_record(output[0], b) && same_record(output[1], c);
  };
  const auto attempt = [&](const std::vector<ResidualKey> &keys,
                           const std::vector<ResidualEdit> &changes) {
    return reconcile_records(prior, keys, changes, uid, level, area,
                             old_resolve, new_resolve, output);
  };
  check(!attempt(affected, {{std::nullopt, c}}) && intact(), "missing affected old edit");
  check(!attempt({record_key(a)}, {{std::nullopt, next_a}}) && intact(), "implicit overwrite");
  Record stale = a;
  stale.low[0] = 0x34000000;
  check(!attempt(affected, {{stale, next_a}, {std::nullopt, c}}) && intact(), "stale prior low");
  check(!attempt({record_key(c)}, edits) && intact(), "edit outside region");
  check(!attempt({record_key(a), record_key(a)}, {{a, next_a}}) && intact(), "duplicate affected key");
  check(!attempt(affected, {{a, next_a}, {a, next_a}}) && intact(), "duplicate edit");
  check(!attempt({record_key(c)}, {{std::nullopt, c}}) && intact(), "stale retained high");
  Record wrong_level = next_a;
  wrong_level.level = 3;
  check(!attempt(affected, {{a, wrong_level}, {std::nullopt, c}}) && intact(), "wrong level");
  Record nonfinite = next_a;
  nonfinite.low[0] = 0x7f800000;
  check(!attempt(affected, {{a, nonfinite}, {std::nullopt, c}}) && intact(), "nonfinite low");
  check(!reconcile_records(prior, affected, edits, uid, level, area,
                           new_resolve, new_resolve, output) && intact(), "stale before high");
  check(!reconcile_records(prior, affected, edits, uid, level, area, old_resolve,
                           [](const Record &) -> bool { throw 1; }, output) && intact(),
        "validation exception leaves output intact");
  check(reconcile_records(output, {record_key(b), record_key(c)},
                          {{b, std::nullopt}, {c, std::nullopt}}, uid, level, area,
                          new_resolve, new_resolve, output) && output.empty(), "explicit empty result");
}
