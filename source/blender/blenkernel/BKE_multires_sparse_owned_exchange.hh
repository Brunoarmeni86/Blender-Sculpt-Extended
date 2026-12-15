/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace blender::bke::multires_transaction {

/* The caller owns the target slots and their installed allocations. Slot
 * addresses are valid only while bound under the native boundary. Release
 * the binding before retiring the view or replacing its descriptor directory.
 * Each alternate allocation is owned by this object. Null is implicit. */
/*
 * No sharing of non-null allocations across slots or frames is allowed.
 * External topology, identity, bytes, readers and revision admission remain
 * the responsibility of the native owner and ChannelPlan. */
template<typename T, typename Release> class SparseOwnedExchange {
 public:
  using Pointer = std::unique_ptr<T, Release>;
  static_assert(std::is_nothrow_invocable_v<Release &, T *>);
  static_assert(std::is_nothrow_default_constructible_v<Release>);
  static_assert(std::is_nothrow_move_constructible_v<Release>);

 private:
  struct Entry {
    uint64_t key;
    T **slot;
    T *expected;
    Pointer alternate;
  };
  std::vector<Entry> entries_;
  bool sealed_ = false;

 public:
  SparseOwnedExchange() = default;
  SparseOwnedExchange(const SparseOwnedExchange &) = delete;
  SparseOwnedExchange &operator=(const SparseOwnedExchange &) = delete;

  /* Reserve the entire binding directory before adopting any payload.
   * Callers can then refuse on capacity failure with all owners intact. */
  bool reserve(const std::size_t count)
  {
    if (sealed_ || !entries_.empty() || count > entries_.max_size()) {
      return false;
    }
    try {
      entries_.reserve(count);
    }
    catch (...) {
      return false;
    }
    return true;
  }

  /* Adoption occurs only after allocation of the bookkeeping succeeds.
   * Failure leaves the caller's alternate and live slot unchanged. */
  bool add(T *&slot, Pointer &alternate)
  {
    return add(uint64_t(entries_.size()), slot, alternate);
  }

  bool add(uint64_t key, T *&slot, Pointer &alternate)
  {
    if (sealed_ || (!slot && !alternate) || (slot && slot == alternate.get())) return false;
    for (const auto &entry : entries_) {
      if (entry.key == key || entry.slot == &slot ||
          (slot && (slot == entry.expected || slot == entry.alternate.get())) ||
          (alternate && (alternate.get() == entry.expected ||
                         alternate.get() == entry.alternate.get()))) return false;
    }
    try {
      entries_.push_back({key, &slot, slot, Pointer{}});
    }
    catch (...) {
      return false;
    }
    entries_.back().alternate = std::move(alternate);
    return true;
  }

  std::size_t size() const { return entries_.size(); }

  bool current() const noexcept
  {
    for (const auto &entry : entries_) {
      if (!entry.slot || *entry.slot != entry.expected) return false;
    }
    return true;
  }

  bool seal() noexcept
  {
    if (sealed_ || entries_.empty() || !current()) return false;
    sealed_ = true;
    return true;
  }

  bool ready() const noexcept { return sealed_ && current(); }

  /* Keep the owned alternate allocations and opaque expected identities,
   * but never retain the addresses of native slots across a boundary.
   * The original owner must call this before destroying its slots. */
  void release_binding() noexcept
  {
    if (sealed_) {
      for (auto &entry : entries_) entry.slot = nullptr;
    }
  }

  /* SYMFINAL02 P0: hand off already-owned alternates to a pre-reserved
   * recovery owner without allocating or dereferencing native slots.
   * A bound, partial, unsealed, or occupied handoff is refused.
   * This is NOT a remedy for ambiguous allocation ownership: callers
   * must prove disjointness and retain the actual owner lifetime before
   * using this primitive. It conveys no publication authority. */
  bool can_transfer_unbound_to(const SparseOwnedExchange &destination) const noexcept
  {
    if (this == &destination || destination.sealed_ || !destination.entries_.empty() ||
        (entries_.empty() ? sealed_ : !sealed_)) {
      return false;
    }
    for (const auto &entry : entries_) {
      if (entry.slot) return false;
    }
    return true;
  }

  bool transfer_unbound_to(SparseOwnedExchange &destination) noexcept
  {
    if (!can_transfer_unbound_to(destination)) return false;
    /* std::allocator vector swap is non-allocating and non-throwing.
     * Preserve opaque expected identities and every unique_ptr deleter. */
    entries_.swap(destination.entries_);
    std::swap(sealed_, destination.sealed_);
    return true;
  }

  /* Resolve every stable key using an independently admitted current
   * owner, topology and storage lease. Do not dereference the old slots.
   * A changed page allocation is a refusal, not an automatic rebase.
   * The resolver must return a currently valid slot or nullptr; it must
   * not change any slot or perform publication. On failure remain unbound.
   * This checks pointer identity, not payload bytes or native lifetime. */
  template<typename Resolve> bool rebind(Resolve &&resolve)
  {
    if (!sealed_ || entries_.empty()) return false;
    for (const auto &entry : entries_) if (entry.slot) return false;
    try {
      for (auto &entry : entries_) {
        T **slot = resolve(entry.key);
        if (!slot || *slot != entry.expected) {
          release_binding();
          return false;
        }
        for (const auto &previous : entries_) {
          if (previous.slot == slot) {
            release_binding();
            return false;
          }
        }
        entry.slot = slot;
      }
    }
    catch (...) {
      release_binding();
      return false;
    }
    /* A later resolver may have invalidated an earlier slot. Check the
     * complete resolved set before granting readiness, not just each key
     * at the instant it was returned. External lifetime is still required. */
    if (!current()) {
      release_binding();
      return false;
    }
    return true;
  }

  /* Only call inside the serialized, validated no-fail publication callback.
   * After the exchange, the object owns the formerly installed allocations.
   * The same object can reverse for Undo/Redo after fresh external validation.
   * Never invoke if the target has changed, been freed, or has active readers. */
  void exchange_unchecked() noexcept
  {
    for (auto &entry : entries_) {
      T *old = *entry.slot;
      *entry.slot = entry.alternate.release();
      entry.alternate.reset(old);
      entry.expected = *entry.slot;
    }
  }
};

/* Rebind one heterogeneous transaction as a unit. A later group can
 * fail after an earlier group has resolved, so discard every borrowed
 * address on refusal while retaining the alternate allocations. */
template<typename Pages, typename Axis, typename Low,
         typename ResolvePage, typename ResolveAxis, typename ResolveLow>
bool rebind_owned_exchange_groups(Pages &pages,
                                  Axis &axis,
                                  Low &low,
                                  const ResolvePage &resolve_page,
                                  const ResolveAxis &resolve_axis,
                                  const ResolveLow &resolve_low)
{
  if ((!pages.size() || pages.rebind(resolve_page)) &&
      (!axis.size() || axis.rebind(resolve_axis)) &&
      (!low.size() || low.rebind(resolve_low)) &&
      (!pages.size() || pages.ready()) &&
      (!axis.size() || axis.ready()) &&
      (!low.size() || low.ready()))
  {
    return true;
  }
  pages.release_binding();
  axis.release_binding();
  low.release_binding();
  return false;
}

/* A reversible, heterogeneous store sequence, not a publication authority.
 * The caller owns all slot lifetimes and holds exclusion across the entire
 * call. Each step is its own inverse, does not allocate and cannot throw.
 * The readiness callback must not dereference retired storage; it checks
 * already pinned, bound slots. The verifier may fail or throw, but must
 * never retire the binding or mutate the installed slots. */
enum class RehearsalResult { Refused, Verified, RolledBack, Fatal };

template<typename Ready, typename Step, typename Verify>
RehearsalResult rehearse_steps(const int count,
                               const Ready &ready,
                               const Step &step,
                               const Verify &verify) noexcept
{
  static_assert(std::is_nothrow_invocable_r_v<bool,const Ready &>);
  static_assert(std::is_nothrow_invocable_v<const Step &,int>);
  if (count<=0 || !ready()) return RehearsalResult::Refused;
  for (int i=1;i<=count;++i) {
    step(i);
    /* If a slot is no longer the expected one, never exchange it again.
     * Caller must quarantine the owner instead of unwinding unknown slots. */
    if (!ready()) return RehearsalResult::Fatal;
  }
  bool verified=false;
  try {
    verified=bool(verify());
  }
  catch (...) {
    verified=false;
  }
  if (!ready()) return RehearsalResult::Fatal;
  for (int i=count;i>=1;--i) {
    step(i);
    if (!ready()) return RehearsalResult::Fatal;
  }
  return verified ? RehearsalResult::Verified : RehearsalResult::RolledBack;
}

}  // namespace blender::bke::multires_transaction
