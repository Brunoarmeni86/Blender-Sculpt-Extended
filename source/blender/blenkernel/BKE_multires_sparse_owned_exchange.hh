/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace blender::bke::multires_transaction {

/* The caller owns the target slots and their installed allocations, with
 * stable slot addresses until this exchange is destroyed. Each alternate
 * allocation is owned by this object. Null represents an implicit page.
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

  /* Adoption occurs only after allocation of the bookkeeping succeeds.
   * Failure leaves the caller's alternate and live slot unchanged. */
  bool add(T *&slot, Pointer &alternate)
  {
    if (sealed_ || (!slot && !alternate) || (slot && slot == alternate.get())) return false;
    for (const auto &entry : entries_) {
      if (entry.slot == &slot ||
          (slot && (slot == entry.expected || slot == entry.alternate.get())) ||
          (alternate && (alternate.get() == entry.expected ||
                         alternate.get() == entry.alternate.get()))) return false;
    }
    try {
      entries_.push_back({&slot, slot, Pointer{}});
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
      if (*entry.slot != entry.expected) return false;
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

}  // namespace blender::bke::multires_transaction
