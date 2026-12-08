/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

#include "BKE_multires_transaction.hh"
#include "BKE_multires_xperf_journal.hh"

namespace blender::bke::multires_corrections {

/* Q06A/B: bounded private evidence only. No live pointer, serialized ID,
 * persistent layer representation, or publication authority. In particular
 * RawPosition is a fixed-state witness, NOT an additive layer contribution.
 * An owner must supply non-reused identities and independently verify all
 * dependencies under a quiescent lifetime before using any candidate. */
enum class Domain : uint8_t { Payload, Tangent, RawPosition };
using Bits = std::array<uint32_t, 3>;
using multires_changes::Channel;
using multires_changes::Revisions;
constexpr auto dependencies = multires_changes::bit(Channel::Positions) |
                              multires_changes::bit(Channel::Masks) |
                              multires_changes::bit(Channel::Visibility) |
                              multires_changes::bit(Channel::Topology);

inline bool finite_word(uint32_t word)
{
  return (word & 0x7f800000u) != 0x7f800000u;
}
inline bool finite(const Bits &bits)
{
  return std::all_of(bits.begin(), bits.end(), finite_word);
}

/* Stack and cage epochs must change on all relevant mutations, including
 * weight, layer ordering, visibility, level, evaluated cage and undo/reload.
 * These are contracts for a future owner, not inferred from a hash. */
struct Scope {
  xperf::Ticket ticket{};
  uint64_t stack_epoch = 0, cage_epoch = 0;
  Revisions revisions{};

  bool valid() const
  {
    return ticket.valid() && ticket.level <= 13 && stack_epoch && cage_epoch &&
           !revisions.exhausted;
  }

  bool matches(const Scope &other) const
  {
    return valid() && other.valid() && ticket == other.ticket &&
           stack_epoch == other.stack_epoch && cage_epoch == other.cage_epoch &&
           revisions.matches(other.revisions, dependencies);
  }
};

/* For Payload/Tangent the key refers to the native layer corner/sample.
 * For RawPosition it refers to a canonical owner-resolved raw sample;
 * exact PTEX lookup/alias membership must be independently checked.
 * A layer ordinal, raw address or grid index is NOT a durable identity. */
struct Key {
  uint64_t layer = 0, corner = 0;
  uint32_t sample = 0;
  Domain domain = Domain::Payload;

  bool operator<(const Key &other) const
  {
    return std::tie(layer, corner, sample, domain) <
           std::tie(other.layer, other.corner, other.sample, other.domain);
  }

  bool operator==(const Key &other) const
  {
    return !(*this < other) && !(other < *this);
  }
};

struct Record {
  Key key{};
  uint64_t group = 0;
  Bits expected{}, proposed{};
  uint32_t strength_bits = 0;

  bool valid(const Scope &scope) const
  {
    const auto domain = key.domain;
    return key.layer && key.corner && key.sample < uint32_t(scope.ticket.area) &&
           group && (domain == Domain::Payload || domain == Domain::Tangent ||
                     domain == Domain::RawPosition) &&
           finite(expected) && finite(proposed) && expected != proposed &&
           finite_word(strength_bits) && (strength_bits & 0x7fffffffu) != 0;
  }
};

enum class Result { Refused, Prepared, Stale, Invalid, Budget, Unverified };

/* Own a sorted, sparse set of evidence for ONE exact snapshot. It does not
 * apply any record. A failed stage leaves the previous snapshot unchanged.
 * No merge or automatic carry across epochs. The native owner may instead
 * prepare an entirely new independently verified set at a later boundary.
 * Group completeness is explicitly delegated to the independent verifier.
 * The record budget covers the owned record array, not process RSS. */
class Registry {
  Scope scope_{};
  std::vector<Record> records_;
  bool ready_ = false;

 public:
  static constexpr size_t max_records = 65536;
  static constexpr size_t default_budget = 4 * 1024 * 1024;

  Registry() = default;
  Registry(const Registry &) = delete;
  Registry &operator=(const Registry &) = delete;
  Registry(Registry &&) = delete;
  Registry &operator=(Registry &&) = delete;

  bool current(const Scope &scope) const { return ready_ && scope_.matches(scope); }

  void invalidate() noexcept
  {
    ready_ = false;
    std::vector<Record>().swap(records_);
  }

  /* Whole-group verification is mandatory, including the empty replacement.
   * The verifier receives const records, no native pointers or write hooks.
   * It must check the complete independent surface, eligibility, provenance,
   * group closure and current owner identity. It must not reenter this
   * registry, mutate the captured scope or retain the record references.
   * Caller must serialize prepare, invalidation and inspection. */
  template<typename Verify, typename ReadScope>
  Result prepare(const Scope scope, const std::vector<Record> &input,
                 size_t budget, Verify verify, ReadScope read_scope)
  {
    using multires_transaction::Plan;
    if (!scope.valid()) return Result::Invalid;
    Plan plan(budget);
    if (input.size() > max_records || !plan.reserve(input.size(), sizeof(Record))) {
      return Result::Budget;
    }
    try {
      if (!scope.matches(read_scope())) return Result::Stale;
      std::vector<Record> candidate(input);
      std::sort(candidate.begin(), candidate.end(),
                [](const Record &a, const Record &b) { return a.key < b.key; });
      for (size_t i = 0; i < candidate.size(); ++i) {
        if (!candidate[i].valid(scope) ||
            (i && candidate[i - 1].key == candidate[i].key)) return Result::Invalid;
      }
      if (!verify(scope, static_cast<const std::vector<Record> &>(candidate))) {
        return Result::Unverified;
      }
      if (!scope.matches(read_scope())) return Result::Stale;
      if (!plan.seal(true)) return Result::Refused;
      scope_ = scope;
      records_.swap(candidate);
      ready_ = true;
      return Result::Prepared;
    }
    catch (...) {
      return Result::Refused;
    }
  }

  /* Return an owned copy, never a borrowed reference with an unbounded
   * lifetime. A snapshot is evidence only and must be revalidated before
   * an independent native reconstruction or publication attempt. */
  bool copy_evidence(const Scope &scope, std::vector<Record> &out) const
  {
    if (!current(scope)) return false;
    try {
      std::vector<Record> copy(records_);
      out.swap(copy);
      return true;
    }
    catch (...) {
      return false;
    }
  }
};

}  // namespace blender::bke::multires_corrections
