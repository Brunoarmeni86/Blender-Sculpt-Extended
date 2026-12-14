/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstddef>
#include <vector>
#include <algorithm>
#include <type_traits>
#include "BKE_multires_change_contract.hh"

namespace blender::bke::multires_transaction {

/* Non-owning staging contract. Owners allocate and validate all payloads
 * before seal(); publication must consist exclusively of no-fail exchanges.
 * This object does not itself provide rollback or synchronization. */
/* Shared preflight for acquired attribute spans; zero-sized spans are valid. */
constexpr bool writer_valid(const bool acquired, const bool domain_matches,
                            const std::size_t actual, const std::size_t expected)
{
  return acquired && domain_matches && actual == expected;
}

enum class State { Preparing, Ready, Published, Aborted };

class Plan {
  std::size_t budget_;
  std::size_t bytes_ = 0;
  State state_ = State::Preparing;

 public:
  explicit constexpr Plan(const std::size_t budget) : budget_(budget) {}
  constexpr State state() const { return state_; }
  constexpr std::size_t bytes() const { return bytes_; }
  constexpr bool reserve(const std::size_t count, const std::size_t element_size)
  {
    if (state_ != State::Preparing) { return false; }
    if (!element_size || count > (budget_ - bytes_) / element_size) {
      state_ = State::Aborted;
      return false;
    }
    bytes_ += count * element_size;
    return true;
  }
  constexpr bool seal(const bool validated)
  {
    if (state_ != State::Preparing) { return false; }
    state_ = validated ? State::Ready : State::Aborted;
    return validated;
  }
  constexpr bool abort()
  {
    if (state_ == State::Published) { return false; }
    state_ = State::Aborted;
    return true;
  }
  /* Called only after the owner has completed no-fail publication. */
  constexpr bool mark_published()
  {
    if (state_ != State::Ready) { return false; }
    state_ = State::Published;
    return true;
  }
};

/* Multi-channel publication gate. Reuses Plan's checked arithmetic.
 * No payload types are imposed: geometry vectors, float colors/masks,
 * categorical IDs and bitmaps may have different owners and layouts.
 * owner_epoch is a non-reused runtime binding supplied by the native owner.
 * The owner must serialize stage/seal/publish and verify ordered topology,
 * every descriptor and all external edits. Notification revisions alone
 * are not sufficient proof of current data or persistent identity. */
class ChannelPlan {
  using Revisions = multires_changes::Revisions;
  using Mask = multires_changes::ChannelMask;
  using Channel = multires_changes::Channel;
  Plan plan_;
  uint64_t owner_epoch_;
  Revisions initial_;
  Mask writes_;
  Mask reads_;
  Mask prepared_ = 0;
  bool current(uint64_t owner_epoch, const Revisions &revisions) const
  {
    return owner_epoch != 0 && owner_epoch == owner_epoch_ &&
           initial_.matches(revisions, reads_ | writes_);
  }

 public:
  ChannelPlan(size_t budget, uint64_t owner_epoch, const Revisions &initial,
              Mask writes, Mask reads)
      : plan_(budget), owner_epoch_(owner_epoch), initial_(initial),
        writes_(writes), reads_(reads)
  {
    using namespace multires_changes;
    if (!owner_epoch || !writes || !valid_mask(writes) || !valid_mask(reads) ||
        initial.exhausted ||
        ((writes & bit(Channel::Topology)) && writes != all_channels)) {
      plan_.abort();
    }
  }
  State state() const { return plan_.state(); }
  size_t bytes() const { return plan_.bytes(); }
  bool reserve(Channel channel, size_t count, size_t element_size)
  {
    if (!(writes_ & multires_changes::bit(channel)) ||
        (prepared_ & multires_changes::bit(channel))) {
      plan_.abort();
      return false;
    }
    return plan_.reserve(count, element_size);
  }
  /* Validation includes even implicit/empty channels; no silent omitted
   * channel on a topology transaction. May reserve zero-byte payloads. */
  bool prepared(Channel channel, bool valid)
  {
    const Mask b = multires_changes::bit(channel);
    if (plan_.state()!=State::Preparing) { return false; }
    if (!valid || !(writes_ & b) || (prepared_ & b)) {
      plan_.abort();
      return false;
    }
    prepared_ |= b;
    return true;
  }
  bool seal(uint64_t owner_epoch, const Revisions &revisions, bool external_validated)
  {
    return plan_.seal(external_validated && current(owner_epoch, revisions) &&
                      prepared_ == writes_);
  }
  bool prepare_next(uint64_t owner_epoch, const Revisions &revisions, Revisions &next) const
  {
    if (plan_.state() != State::Ready || !current(owner_epoch, revisions)) {
      return false;
    }
    next = revisions;
    return next.notify(writes_);
  }
  /* Only no-fail exchanges after validation, not a rollback mechanism.
   * Check revision capacity BEFORE publishing any payload. A callback
   * which allocates or mutates outside the declared set violates the
   * contract even if it is marked noexcept. */
  template<typename Publish> bool publish(uint64_t owner_epoch, Revisions &revisions,
                                          Publish &&exchange_noexcept)
  {
    static_assert(std::is_nothrow_invocable_v<Publish>);
    if (plan_.state()!=State::Ready) { return false; }
    Revisions next;
    if (!prepare_next(owner_epoch, revisions, next)) {
      plan_.abort();
      return false;
    }
    exchange_noexcept();
    revisions = next;
    return plan_.mark_published();
  }
  bool abort() { return plan_.abort(); }
};

enum class PairedExchangeResult { Refused, VerifiedAndRestored, FailedAndRestored, Unsafe };

/* Exercise a sealed forward and reverse plan under the caller's exclusion.
 * A verifier may throw. If it invalidates a slot, report Unsafe without
 * attempting to write through that binding. */
template<typename Ready, typename Install, typename Verify, typename Restore>
PairedExchangeResult verify_and_restore(ChannelPlan &forward,
                                        ChannelPlan &reverse,
                                        uint64_t owner_epoch,
                                        multires_changes::Revisions &revisions,
                                        const Ready &ready,
                                        const Install &install,
                                        const Verify &verify,
                                        const Restore &restore)
{
  static_assert(std::is_nothrow_invocable_r_v<bool, const Ready &>);
  multires_changes::Revisions installed, restored;
  if (!forward.prepare_next(owner_epoch, revisions, installed) ||
      !reverse.prepare_next(owner_epoch, installed, restored) || !ready() ||
      !forward.publish(owner_epoch, revisions, install))
  {
    return PairedExchangeResult::Refused;
  }
  bool verified = false;
  try {
    verified = bool(verify());
  }
  catch (...) {
    verified = false;
  }
  if (!ready() || !reverse.publish(owner_epoch, revisions, restore) ||
      revisions.exhausted || revisions.channel != restored.channel)
  {
    return PairedExchangeResult::Unsafe;
  }
  return verified ? PairedExchangeResult::VerifiedAndRestored :
                    PairedExchangeResult::FailedAndRestored;
}

/* Sparse capture/dirty index set. Callers must bind indices to the current
 * topology and supply the correct dependency adjacency before publication. */
class SparseRegions {
  std::size_t extent_;
  std::vector<std::size_t> indices_;

 public:
  explicit SparseRegions(std::size_t extent) : extent_(extent) {}
  bool add(std::size_t index)
  {
    if (index >= extent_) {
      return false;
    }
    const auto it = std::lower_bound(indices_.begin(), indices_.end(), index);
    if (it == indices_.end() || *it != index) {
      indices_.insert(it, index);
    }
    return true;
  }
  const std::vector<std::size_t> &indices() const { return indices_; }
  bool reserve_payload(Plan &plan, std::size_t bytes_per_grid) const
  {
    return plan.reserve(indices_.size(), bytes_per_grid);
  }
  /* One-ring expansion uses the original seed set, never newly added entries.
   * Invalid adjacency leaves the set unchanged. */
  template<typename Neighbors> bool expand_one_ring(Neighbors neighbors)
  {
    std::vector<std::size_t> staged = indices_;
    for (const auto index : indices_) {
      for (const auto neighbor : neighbors(index)) {
        if (static_cast<std::size_t>(neighbor) >= extent_) {
          return false;
        }
        staged.push_back(static_cast<std::size_t>(neighbor));
      }
    }
    std::sort(staged.begin(), staged.end());
    staged.erase(std::unique(staged.begin(), staged.end()), staged.end());
    indices_.swap(staged);
    return true;
  }
};

namespace contract {
constexpr bool budget()
{
  Plan p(16);
  return p.reserve(3, 4) && !p.reserve(2, 4) &&
         p.bytes() == 12 && p.state() == State::Aborted && !p.seal(true);
}
constexpr bool lifecycle()
{
  Plan p(16);
  return p.reserve(4, 4) && p.seal(true) && !p.reserve(1, 1) &&
         p.mark_published() && !p.abort() && !p.mark_published();
}
static_assert(budget());
static_assert(lifecycle());
}  // namespace contract
}  // namespace blender::bke::multires_transaction
