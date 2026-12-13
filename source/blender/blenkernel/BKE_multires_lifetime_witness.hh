/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <atomic>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <memory>

namespace blender::bke::multires_journal {

/* D4.3B1: observation only, no native allocation lifetime guarantee.
 * The existing Blender execution contract must serialize access to the
 * source object, including witness acquisition. A weak witness lets a
 * later caller detect a destroyed instance without dereferencing its
 * former address. It cannot close the race between check and use.
 */
inline bool native_lifetime_probe_enabled()
{
  static const bool enabled = [] {
    const char *batch = std::getenv("BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539");
    const char *life = std::getenv("BLENDER_MULTIRES_LIFETIME_PROBE_T1539");
    const char *separate = std::getenv("BLENDER_MULTIRES_SEPARATE_CCG_RETIRE_V01");
    const char *session = std::getenv("BLENDER_MULTIRES_SEPARATE_SESSION_V01");
    return (batch && batch[0] == '1' && batch[1] == '\0' &&
            life && life[0] == '1' && life[1] == '\0') ||
           (separate && separate[0] == '1' && separate[1] == '\0') ||
           (session && session[0] == '1' && session[1] == '\0');
  }();
  return enabled;
}

/* Runtime instance identities: no wrap, reuse or pointer-derived identity.
 * Separate from the original-owner ledger. Zero means unavailable/exhausted. */
inline uint64_t allocate_lifetime_generation(std::atomic<uint64_t> &next)
{
  uint64_t n = next.load(std::memory_order_relaxed);
  while (n && n != std::numeric_limits<uint64_t>::max()) {
    if (next.compare_exchange_weak(n, n + 1, std::memory_order_relaxed)) {
      return n;
    }
  }
  return 0;
}
inline std::atomic<uint64_t> next_lifetime_generation{1};

class LifetimeWitness {
 public:
  struct State {
    const uint64_t generation;
    std::atomic<bool> alive{true};
    explicit State(uint64_t id) : generation(id) {}
  };

 private:
  const std::shared_ptr<State> state_;

 public:
  explicit LifetimeWitness(bool enabled)
      : state_(enabled ? std::make_shared<State>(
                             allocate_lifetime_generation(next_lifetime_generation)) :
                         nullptr)
  {}
  LifetimeWitness(const LifetimeWitness &) = delete;
  LifetimeWitness &operator=(const LifetimeWitness &) = delete;
  ~LifetimeWitness() { retire(); }

  std::weak_ptr<const State> observe() const { return state_; }
  void retire()
  {
    if (state_) {
      state_->alive.store(false, std::memory_order_release);
    }
  }
};

/* Pointer equality is necessary, never sufficient. Control block identity
 * distinguishes allocator reuse when rebinding an observed native view.
 * No pointer is dereferenced here and a live witness owns no native data.
 */
class BorrowedLifetime {
  const void *address_ = nullptr;
  std::weak_ptr<const LifetimeWitness::State> state_;

 public:
  void bind(const void *address, const LifetimeWitness *witness)
  {
    address_ = address;
    state_ = address && witness ? witness->observe() :
                                 std::weak_ptr<const LifetimeWitness::State>{};
  }

  bool matches(const void *address) const
  {
    if (!address || address != address_) {
      return false;
    }
    const auto state = state_.lock();
    return state && state->generation && state->alive.load(std::memory_order_acquire);
  }

  /* An observation, not a lease on the underlying CCG allocation. */
  uint64_t generation() const
  {
    const auto state = state_.lock();
    return state && state->alive.load(std::memory_order_acquire) ? state->generation : 0;
  }

  bool same_instance(const void *address, const LifetimeWitness &witness) const
  {
    const auto other = witness.observe();
    return matches(address) && !state_.owner_before(other) && !other.owner_before(state_);
  }
};

}  // namespace blender::bke::multires_journal
