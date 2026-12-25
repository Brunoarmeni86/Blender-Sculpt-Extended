/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <exception>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

#include "DNA_meshdata_types.h"
#include "multires_shared_page_v00.hh"

namespace blender::bke::multires_layers::resident_high {

/* M05-V02 bridge for a native High descriptor and its explicitly associated
 * compact token. This does not attach tokens to live layer storage yet.
 *
 * The caller owns descriptor lifetime and serializes token acquisition and
 * mutable use. MDisps::disps is a borrowed mirror once a token is present,
 * never an additional owning allocation. Hidden and CD_MDISPS base storage
 * are outside this contract. Do not copy/free managed MDisps as raw owners. */
/* Legacy exclusive-owner operations. These must never receive a managed
 * descriptor (its disps pointer is then borrowed). Keeping the raw paths
 * explicit allows call sites to be migrated before sharing is admitted. */
inline void legacy_release(MDisps &grid)
{
  MEM_delete(grid.disps);
  grid.disps = nullptr;
}

inline void legacy_publish_missing(MDisps &grid, float (*&staged)[3])
{
  BLI_assert(grid.disps == nullptr);
  grid.disps = std::exchange(staged, nullptr);
}

/* Exclusive legacy allocation boundary. The caller must still prove that
 * this descriptor is not managed and serialize its subsequent writes. */
inline void legacy_allocate_missing(MDisps &grid, const int samples, const bool zeroed,
                                    const char *name)
{
  BLI_assert(grid.disps == nullptr && samples > 0);
  grid.disps = zeroed ? MEM_new_array_zeroed<float[3]>(samples, name) :
                        MEM_new_array_uninitialized<float[3]>(samples, name);
}

/* Preserve the entire legacy allocation, including any trailing capacity.
 * The registration callback runs before publication (Separate fault journal). */
template<typename Register>
inline void legacy_copy_high(MDisps &dst, const MDisps &src, uint64_t *bytes,
                             Register &&register_allocation)
{
  BLI_assert(&dst != &src && dst.disps == nullptr);
  if (!src.disps) {
    return;
  }
  if (bytes) {
    *bytes += MEM_allocN_len(src.disps);
  }
  dst.disps = register_allocation(MEM_dupalloc(src.disps));
}

inline void legacy_exchange(MDisps &a, MDisps &b)
{
  std::swap(a.disps, b.disps);
}

/* Remapping transfers both allocations and descriptor metadata. */
inline void legacy_transfer_descriptor(MDisps &dst, MDisps &src)
{
  BLI_assert(&dst != &src && dst.disps == nullptr && dst.hidden == nullptr);
  dst = src;
  src = {};
}

inline bool layout_valid(const MDisps &grid)
{
  return grid.level > 0 && SharedDisplacementPage::valid_size(grid.totdisp);
}

inline bool matches(const MDisps &grid, const SharedDisplacementPage &owner)
{
  return layout_valid(grid) && grid.disps == owner.data() &&
         (!grid.disps || owner.size() == grid.totdisp);
}

inline void mirror(MDisps &grid, const SharedDisplacementPage &owner)
{
  /* DNA has a mutable pointer field. Its mutability is governed by the
   * owning sidecar and the external write boundary, not by this address. */
  grid.disps = const_cast<float (*)[3]>(owner.data());
}

/* Explicit transition from a proven exclusive typed MEM allocation.
 * Never call with a borrowed descriptor, a shallow copy or foreign allocator. */
inline bool adopt_exclusive(MDisps &grid, SharedDisplacementPage &owner)
{
  if (!layout_valid(grid) || owner.data()) {
    return false;
  }
  if (!grid.disps) {
    return true;
  }
  if (!owner.adopt(grid.disps, grid.totdisp)) {
    return false;
  }
  mirror(grid, owner);
  return true;
}

/* Source must already be managed (or sparse); destination must be empty and
 * have independent descriptor storage. Hidden/level/count are not copied. */
inline bool share_into(const MDisps &src,
                       const SharedDisplacementPage &src_owner,
                       MDisps &dst,
                       SharedDisplacementPage &dst_owner)
{
  if (&src == &dst || &src_owner == &dst_owner || !matches(src, src_owner) ||
      !matches(dst, dst_owner) || dst.disps || src.level != dst.level ||
      src.totdisp != dst.totdisp) {
    return false;
  }
  dst_owner = src_owner;
  mirror(dst, dst_owner);
  return true;
}

/* Single-grid compatibility path. Multi-grid transactions must stage all
 * necessary detaches before publishing any pointer. */
inline float (*ensure_mutable(MDisps &grid, SharedDisplacementPage &owner))[3]
{
  if (!matches(grid, owner) || !grid.disps) {
    return nullptr;
  }
  auto *data = owner.ensure_mutable();
  if (data) {
    mirror(grid, owner);
  }
  return data;
}

/* Stable token deleter doubles as the ledger's type witness. */
inline void release_separate_high_token(void *p) noexcept
{
  delete static_cast<SharedDisplacementPage *>(p);
}

/* Acquire a second native reference without consuming the ledger token.
 * The caller must keep the ledger serialized for the duration of this call. */
template<typename Ledger>
inline bool acquire_separate_high_token(const MDisps &grid,
                                        const Ledger &ledger,
                                        SharedDisplacementPage &destination)
{
  if (destination.data() || !grid.disps || !layout_valid(grid)) return false;
  const auto *token = static_cast<const SharedDisplacementPage *>(
      ledger.borrow_shared_token(grid.disps, release_separate_high_token));
  if (!token || !matches(grid, *token)) return false;
  destination = *token;
  return true;
}

/* F5-C02: retain an existing managed page in a detached Separate ledger.
 * No raw allocation adoption, descriptor mutation or production activation.
 * Ledger owns the token only after successful registration. */
template<typename Ledger, typename ProtectedPages>
inline bool retain_separate_high(const MDisps &source,
                                 const SharedDisplacementPage &owner,
                                 Ledger &ledger,
                                 const ProtectedPages &protected_pages)
{
  if (!matches(source, owner)) return false;
  if (!source.disps) return true;
  try {
    auto token = std::make_unique<SharedDisplacementPage>(owner);
    if (!ledger.track_shared(source.disps, token.get(), release_separate_high_token,
                             protected_pages)) {
      return false;
    }
    token.release();
    return true;
  }
  catch (...) {
    return false;
  }
}

/* Regional write preparation for a borrowed Separate descriptor. Allocate
 * and register the entire legacy extent before changing the mirror.
 * The source remains pinned until the independent replacement is published.
 * Caller must serialize the descriptor and disarm it before ledger cleanup.
 * Sparse slots are intentionally not materialized by this operation. */
template<typename Ledger, typename ProtectedPages>
inline bool detach_separate_high(MDisps &grid,
                                 Ledger &ledger,
                                 const ProtectedPages &protected_pages,
                                 const int fault_stage = 0)
{
  if (fault_stage < 0 || fault_stage > 4) return false;
  if (!layout_valid(grid)) return false;
  if (!grid.disps) return true;
  if (ledger.contains(grid.disps)) {
    return !ledger.contains_shared(grid.disps) && !protected_pages.contains(grid.disps);
  }
  if (!ledger.contains_shared(grid.disps) || !protected_pages.contains(grid.disps) ||
      MEM_allocN_len(grid.disps) / sizeof(float[3]) < size_t(grid.totdisp)) return false;
  auto *old = grid.disps;
  if (fault_stage == 1) return false;
  auto *copy = static_cast<float (*)[3]>(MEM_dupalloc(old));
  if (!copy) return false;
  const auto release_copy = [](void *p) noexcept {
    MEM_delete(static_cast<float (*)[3]>(p));
  };
  if (fault_stage == 2 || !ledger.track_fresh(copy, release_copy, protected_pages)) {
    release_copy(copy);
    return false;
  }
  if (fault_stage == 3) {
    if (!ledger.transfer(copy)) std::terminate();
    release_copy(copy);
    return false;
  }
  grid.disps = copy;
  if (fault_stage == 4 || !ledger.release_shared(old)) {
    /* The old token was not consumed. Restore the mirror before freeing
     * the replacement; failure of ledger removal is an invariant violation. */
    grid.disps = old;
    if (!ledger.transfer(copy)) std::terminate();
    release_copy(copy);
    return false;
  }
  return true;
}

/* Publication of a completed independent replacement, or explicit sparse
 * removal. The previous owner remains live only while another token pins it.
 * The caller must finish its native invalidation before calling this. */
inline bool replace_prepared(MDisps &grid,
                             SharedDisplacementPage &owner,
                             SharedDisplacementPage &&candidate)
{
  if (&owner == &candidate || !matches(grid, owner) ||
      (candidate.data() && (candidate.size() != grid.totdisp || !candidate.is_exclusive()))) {
    return false;
  }
  owner.swap(candidate);
  mirror(grid, owner);
  candidate = {};
  return true;
}

inline bool exchange(MDisps &a,
                     SharedDisplacementPage &a_owner,
                     MDisps &b,
                     SharedDisplacementPage &b_owner)
{
  if (&a == &b || &a_owner == &b_owner || !matches(a, a_owner) ||
      !matches(b, b_owner) || a.level != b.level || a.totdisp != b.totdisp) {
    return false;
  }
  a_owner.swap(b_owner);
  mirror(a, a_owner);
  mirror(b, b_owner);
  return true;
}

/* Refuse unmanaged non-null payloads rather than guessing ownership. */
inline bool release(MDisps &grid, SharedDisplacementPage &owner)
{
  return replace_prepared(grid, owner, SharedDisplacementPage{});
}


/* V04: independently owned native High descriptor snapshot. No hidden or
 * correction ownership is implied. Never install this directory in a legacy
 * layer whose destructor deletes raw payloads. Acquisition and writes require
 * the same external serialization as SharedDisplacementPage. */
class NativeHighDirectory {
  std::vector<SharedDisplacementPage> owners_;
  std::vector<MDisps> grids_;
  static uint64_t next_identity() noexcept
  {
    static std::atomic<uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
  }
  uint64_t identity_ = next_identity();

 public:
  explicit NativeHighDirectory(const size_t count) : owners_(count), grids_(count) {}
  NativeHighDirectory(const NativeHighDirectory &other)
      : owners_(other.owners_), grids_(other.grids_)
  {
  }
  NativeHighDirectory(NativeHighDirectory &&other) noexcept
  {
    owners_.swap(other.owners_);
    grids_.swap(other.grids_);
    other.identity_ = next_identity();
  }
  NativeHighDirectory &operator=(NativeHighDirectory other) noexcept
  {
    owners_.swap(other.owners_);
    grids_.swap(other.grids_);
    identity_ = next_identity();
    return *this;
  }

  size_t size() const { return grids_.size(); }
  const MDisps *data() const { return grids_.data(); }

  /* F5-C04-B1: acquire a real managed token for a selected detached corner.
   * The destination descriptor must be independent and initially sparse.
   * The caller owns its directory and must disarm it before ledger cleanup.
   * No live runtime binding is installed by this operation. */
  template<typename Ledger, typename ProtectedPages>
  bool retain_separate_corner(const size_t index,
                              MDisps &destination,
                              Ledger &ledger,
                              const ProtectedPages &protected_pages) const
  {
    if (index >= size() || destination.disps ||
        destination.level != grids_[index].level ||
        destination.totdisp != grids_[index].totdisp) {
      return false;
    }
    const std::less<const MDisps *> less;
    if (!less(&destination, grids_.data()) &&
        less(&destination, grids_.data() + size())) {
      return false;
    }
    if (!retain_separate_high(grids_[index], owners_[index], ledger, protected_pages)) {
      return false;
    }
    mirror(destination, owners_[index]);
    return true;
  }


  /* Copy legacy bytes, never adopt an allocation of unknown provenance.
   * Build the entire candidate before exchanging the current directory. */
  bool initialize_from_legacy(const MDisps *source, const size_t count)
  {
    return initialize_high_snapshot(source, count, false);
  }

  /* High-only snapshot: hidden storage remains exclusively with the caller.
   * The returned directory must never substitute for a complete layer.
   * The caller must guarantee readable storage for the declared sample count.
   * Unlike exclusive adoption, copying also accepts non-MEM input buffers. */
  bool initialize_high_snapshot(const MDisps *source,
                                const size_t count,
                                const bool separate_hidden)
  {
    if (count && !source) {
      return false;
    }
    NativeHighDirectory candidate(count);
    for (size_t i = 0; i < count; ++i) {
      const MDisps &src = source[i];
      if (!layout_valid(src) || (src.hidden && !separate_hidden)) {
        return false;
      }
      auto &dst = candidate.grids_[i];
      dst.level = src.level;
      dst.totdisp = src.totdisp;
      if (src.disps) {
        auto page = SharedDisplacementPage::copy_of(src.disps, src.totdisp);
        if (!page.data() ||
            !replace_prepared(dst, candidate.owners_[i], std::move(page))) {
          return false;
        }
      }
    }
    *this = std::move(candidate);
    return true;
  }

  /* PERF02-P02A: prepare two detached High-only directories from a complete
   * disjoint partition. Retain tokens, never copy payload bytes. The source
   * remains authoritative until the caller commits its native transaction.
   * Hidden, correction and native descriptor bindings are outside this API.
   * Caller serializes access and supplies the verified corner mapping. */
  bool prepare_partition(const std::vector<size_t> &first_indices,
                         const std::vector<size_t> &second_indices,
                         NativeHighDirectory &first,
                         NativeHighDirectory &second) const
  try {
    if (&first == this || &second == this || &first == &second ||
        first_indices.empty() || second_indices.empty() ||
        first_indices.size() > size() ||
        second_indices.size() != size() - first_indices.size()) {
      return false;
    }
    std::vector<unsigned char> seen(size(), 0);
    NativeHighDirectory a(first_indices.size()), b(second_indices.size());
    const auto stage = [&](const std::vector<size_t> &indices, NativeHighDirectory &dst) {
      for (size_t i = 0; i < indices.size(); ++i) {
        const size_t j = indices[i];
        if (j >= size() || seen[j] || grids_[j].hidden ||
            !matches(grids_[j], owners_[j])) {
          return false;
        }
        seen[j] = 1;
        dst.grids_[i].level = grids_[j].level;
        dst.grids_[i].totdisp = grids_[j].totdisp;
        dst.owners_[i] = owners_[j];
        mirror(dst.grids_[i], dst.owners_[i]);
      }
      return true;
    };
    if (!stage(first_indices, a) || !stage(second_indices, b)) {
      return false;
    }
    first = std::move(a);
    second = std::move(b);
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* PERF02-P02B: prepare every layer before publishing either detached stack.
   * Each source directory uses the same verified corner partition. No live
   * native binding is changed. Outputs must be detached, not source owners. */
  static bool prepare_partition_stack(
      const std::vector<const NativeHighDirectory *> &sources,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      std::vector<NativeHighDirectory> &first,
      std::vector<NativeHighDirectory> &second)
  try {
    if (&first == &second || sources.empty()) {
      return false;
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      const auto *source = sources[i];
      if (!source || std::find(sources.begin(), sources.begin() + i, source) !=
                         sources.begin() + i) {
        return false;
      }
      for (const auto &directory : first) {
        if (source == &directory) return false;
      }
      for (const auto &directory : second) {
        if (source == &directory) return false;
      }
    }
    std::vector<NativeHighDirectory> a, b;
    a.reserve(sources.size());
    b.reserve(sources.size());
    for (const auto *source : sources) {
      a.emplace_back(0);
      b.emplace_back(0);
      if (!source->prepare_partition(first_indices, second_indices, a.back(), b.back())) {
        return false;
      }
    }
    first.swap(a);
    second.swap(b);
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* Retain an immutable token per native descriptor without copying bytes.
   * The layout must be private and empty; hidden remains separately owned.
   * Reject the entire candidate before publication on a mismatch. */
  bool retain_high_snapshot(const MDisps *layout,
                            const size_t count,
                            const std::vector<SharedDisplacementPage> &pages)
  {
    if ((count && !layout) || pages.size() != count) {
      return false;
    }
    NativeHighDirectory candidate(count);
    for (size_t i = 0; i < count; ++i) {
      if (layout[i].disps || !layout_valid(layout[i]) ||
          (pages[i].data() && pages[i].size() != layout[i].totdisp)) {
        return false;
      }
      candidate.grids_[i].level = layout[i].level;
      candidate.grids_[i].totdisp = layout[i].totdisp;
      candidate.owners_[i] = pages[i];
      mirror(candidate.grids_[i], candidate.owners_[i]);
    }
    *this = std::move(candidate);
    return true;
  }

  /* Consume ONLY a proven exclusive, typed MEM allocation directory. The
   * caller owns the source descriptors and must exclude all native readers
   * and writers. On success the source slots become sparse: this is a
   * destructive transfer, not a way to attach a live legacy master.
   * No High bytes are copied; all potentially failing work precedes transfer. */
  bool take_exclusive_legacy(MDisps *source, const size_t count)
  {
    return take_exclusive_high(source, count, false);
  }

  /* Detached High-only transfer; Hidden stays in the source descriptors. */
  /* C02.5b-01: preparation owns metadata only; source remains untouched.
   * Caller must preserve source identity/layout and exclusive access until commit. */
  static bool prepare_exclusive_high(const MDisps *source,
                                     const size_t count,
                                     const bool separate_hidden,
                                     NativeHighDirectory &prepared)
  {
    if ((count && !source) || (source && source == prepared.grids_.data())) {
      return false;
    }
    NativeHighDirectory candidate(count);
    std::vector<const float (*)[3]> addresses;
    addresses.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      const auto &src = source[i];
      if (!layout_valid(src) || (src.hidden && !separate_hidden)) {
        return false;
      }
      candidate.grids_[i].level = src.level;
      candidate.grids_[i].totdisp = src.totdisp;
      if (src.disps) {
        addresses.push_back(src.disps);
      }
    }
    std::sort(addresses.begin(), addresses.end(), std::less<const float (*)[3]>{});
    if (std::adjacent_find(addresses.begin(), addresses.end()) != addresses.end()) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &src = source[i];
      if (src.disps &&
          (MEM_allocN_len(src.disps) < size_t(src.totdisp) * sizeof(float[3]) ||
           !candidate.owners_[i].prepare_adoption(src.totdisp))) {
        return false;
      }
    }
    prepared = std::move(candidate);
    return true;
  }

  /* Mixed detached staging: retain shared tokens, prepare metadata for
   * private allocations, and preserve sparse slots. No ledger entry is
   * consumed here. Caller must preserve descriptor identity and exclusion. */
  template<typename Ledger, typename ProtectedPages>
  static bool prepare_mixed_separate_high(const MDisps *source,
                                          const size_t count,
                                          const Ledger &ledger,
                                          const ProtectedPages &protected_pages,
                                          NativeHighDirectory &prepared,
                                          std::vector<const float (*)[3]> &witness)
  try {
    if (!source || !count || source == prepared.grids_.data()) return false;
    NativeHighDirectory candidate(count);
    std::vector<const float (*)[3]> addresses;
    addresses.reserve(count);
    std::vector<const float (*)[3]> staged_witness(count, nullptr);
    for (size_t i = 0; i < count; ++i) {
      const auto &src = source[i];
      if (!layout_valid(src)) return false;
      auto &dst = candidate.grids_[i];
      dst.level = src.level;
      dst.totdisp = src.totdisp;
      if (!src.disps) continue;
      addresses.push_back(src.disps);
      staged_witness[i] = src.disps;
      if (ledger.contains_shared(src.disps)) {
        if (!protected_pages.contains(src.disps) ||
            !acquire_separate_high_token(src, ledger, candidate.owners_[i])) {
          return false;
        }
        mirror(dst, candidate.owners_[i]);
      }
      else {
        if (!ledger.contains(src.disps) || protected_pages.contains(src.disps) ||
            MEM_allocN_len(src.disps) / sizeof(float[3]) < size_t(src.totdisp) ||
            !candidate.owners_[i].prepare_adoption(src.totdisp)) {
          return false;
        }
      }
    }
    std::sort(addresses.begin(), addresses.end(), std::less<const float (*)[3]>{});
    if (std::adjacent_find(addresses.begin(), addresses.end()) != addresses.end()) {
      return false;
    }
    prepared = std::move(candidate);
    witness.swap(staged_witness);
    return true;
  }
  catch (...) {
    return false;
  }

  /* Preflight must succeed for every directory in the pair before any
   * commit. The caller must keep the same exclusive mutation boundary. */
  template<typename Ledger>
  static bool validate_mixed_separate_commit(
      const MDisps *source, const size_t count, const Ledger &ledger,
      const NativeHighDirectory &prepared,
      const std::vector<const float (*)[3]> &witness)
  {
    if (!source || count != prepared.size() || count != witness.size()) return false;
    for (size_t i = 0; i < count; ++i) {
      const auto &src = source[i];
      const auto &dst = prepared.grids_[i];
      if (!layout_valid(src) || src.disps != witness[i] ||
          src.level != dst.level || src.totdisp != dst.totdisp) return false;
      if (!src.disps) continue;
      if (dst.disps) {
        if (!ledger.contains_shared(src.disps) ||
            !matches(src, prepared.owners_[i])) return false;
      }
      else if (!ledger.contains(src.disps) || ledger.contains_shared(src.disps)) {
        return false;
      }
    }
    return true;
  }

  /* Internal no-allocation commit. All pair-wide preflights and descriptor
   * disjointness checks must precede this call. Source slots become sparse;
   * caller must bind the native directory before exposing them to readers. */
  template<typename Ledger>
  static void commit_mixed_separate_prevalidated(
      MDisps *source, Ledger &ledger, NativeHighDirectory &prepared) noexcept
  {
    for (size_t i = 0; i < prepared.size(); ++i) {
      auto *raw = source[i].disps;
      if (!raw) continue;
      if (prepared.grids_[i].disps) {
        if (!ledger.release_shared(raw)) std::terminate();
      }
      else {
        if (!ledger.transfer(raw)) std::terminate();
        prepared.owners_[i].commit_adoption(raw);
        mirror(prepared.grids_[i], prepared.owners_[i]);
      }
      source[i].disps = nullptr;
    }
  }

  /* Detached pair/stack transaction staging. Entries must cover both
   * children and the caller must retain exclusive mutation authority.
   * This helper does not attach runtime owners or publish DNA. */
  struct MixedSeparateEntry {
    MDisps *source;
    size_t count;
    NativeHighDirectory *prepared;
    std::vector<const float (*)[3]> witness;
  };

  template<typename Ledger, typename ProtectedPages>
  static bool prepare_mixed_separate_stack(
      std::vector<MixedSeparateEntry> &entries, const Ledger &ledger,
      const ProtectedPages &protected_pages)
  try {
    if (entries.empty()) return false;
    std::vector<NativeHighDirectory> staged;
    std::vector<std::vector<const float (*)[3]>> witnesses(entries.size());
    std::vector<const MDisps *> slots;
    std::vector<const float (*)[3]> pages;
    staged.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
      const auto &entry = entries[i];
      if (!entry.source || !entry.count || !entry.prepared) return false;
      for (size_t j = 0; j < i; ++j) {
        if (entries[j].prepared == entry.prepared) return false;
      }
      staged.emplace_back(0);
      if (!prepare_mixed_separate_high(entry.source, entry.count, ledger,
                                       protected_pages, staged.back(), witnesses[i])) {
        return false;
      }
      for (size_t j = 0; j < entry.count; ++j) {
        slots.push_back(&entry.source[j]);
        if (witnesses[i][j]) pages.push_back(witnesses[i][j]);
      }
    }
    std::sort(slots.begin(), slots.end(), std::less<const MDisps *>{});
    std::sort(pages.begin(), pages.end(), std::less<const float (*)[3]>{});
    if (std::adjacent_find(slots.begin(), slots.end()) != slots.end() ||
        std::adjacent_find(pages.begin(), pages.end()) != pages.end() ||
        std::count_if(pages.begin(), pages.end(), [&](const auto *page) {
          return ledger.contains_shared(page);
        }) != ledger.shared_size()) {
      return false;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
      *entries[i].prepared = std::move(staged[i]);
      entries[i].witness.swap(witnesses[i]);
    }
    return true;
  }
  catch (...) {
    return false;
  }

  /* Final detached stack gate. All fallible census work precedes the
   * first ownership transfer. Caller holds exclusive mutation authority
   * and must attach prepared owners before exposing sparse descriptors. */
  template<typename Ledger>
  static bool commit_mixed_separate_stack(
      std::vector<MixedSeparateEntry> &entries, Ledger &ledger)
  {
    try {
      if (entries.empty()) return false;
      std::vector<const MDisps *> slots;
      std::vector<const float (*)[3]> pages;
      std::vector<const NativeHighDirectory *> outputs;
      size_t shared_count = 0;
      for (const auto &entry : entries) {
        if (!entry.prepared || !entry.count ||
            !validate_mixed_separate_commit(entry.source, entry.count, ledger,
                                             *entry.prepared, entry.witness)) {
          return false;
        }
        outputs.push_back(entry.prepared);
        for (size_t i = 0; i < entry.count; ++i) {
          slots.push_back(&entry.source[i]);
          if (const auto *page = entry.witness[i]) {
            pages.push_back(page);
            shared_count += ledger.contains_shared(page) ? 1 : 0;
          }
        }
      }
      std::sort(slots.begin(), slots.end(), std::less<const MDisps *>{});
      std::sort(pages.begin(), pages.end(), std::less<const float (*)[3]>{});
      std::sort(outputs.begin(), outputs.end(), std::less<const NativeHighDirectory *>{});
      if (std::adjacent_find(slots.begin(), slots.end()) != slots.end() ||
          std::adjacent_find(pages.begin(), pages.end()) != pages.end() ||
          std::adjacent_find(outputs.begin(), outputs.end()) != outputs.end() ||
          shared_count != ledger.shared_size()) {
        return false;
      }
      for (const auto *output : outputs) {
        for (size_t i = 0; i < output->size(); ++i) {
          if (std::binary_search(slots.begin(), slots.end(), &output->data()[i],
                                 std::less<const MDisps *>{})) return false;
        }
      }
    }
    catch (...) {
      return false;
    }
    for (auto &entry : entries) {
      commit_mixed_separate_prevalidated(entry.source, ledger, *entry.prepared);
    }
    return true;
  }

  /* Internal commit: only after successful preparation, under the same
   * exclusion boundary. No allocation or payload copy occurs here. */
  static void commit_prepared_exclusive_high(MDisps *source,
                                             NativeHighDirectory &prepared) noexcept
  {
    for (size_t i = 0; i < prepared.size(); ++i) {
      if (source[i].disps) {
        prepared.owners_[i].commit_adoption(source[i].disps);
        mirror(prepared.grids_[i], prepared.owners_[i]);
      }
    }
  }

  bool take_exclusive_high(MDisps *source, const size_t count, const bool separate_hidden)
  {
    if (source && source == grids_.data()) {
      return false;
    }
    NativeHighDirectory prepared(0);
    if (!prepare_exclusive_high(source, count, separate_hidden, prepared)) {
      return false;
    }
    commit_prepared_exclusive_high(source, prepared);
    *this = std::move(prepared);
    return true;
  }

  /* Return an exclusively owned detached directory to legacy storage.
   * All slots must be empty and layout-compatible. Shared pages cannot
   * escape into raw ownership; reject the whole transaction before mutation. */
  bool return_exclusive_legacy(MDisps *destination, const size_t count) noexcept
  {
    return return_exclusive_high(destination, count, false);
  }

  bool return_exclusive_high(MDisps *destination,
                             const size_t count,
                             const bool separate_hidden) noexcept
  {
    if (count != size() || (count && !destination) ||
        (destination && destination == grids_.data())) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &dst = destination[i];
      const auto &src = grids_[i];
      if (dst.disps || (dst.hidden && !separate_hidden) || dst.level != src.level ||
          dst.totdisp != src.totdisp || !matches(src, owners_[i]) ||
          (src.disps && !owners_[i].is_exclusive())) {
        return false;
      }
    }
    for (size_t i = 0; i < count; ++i) {
      auto &owner = owners_[i];
      if (owner.info_) {
        auto *info = const_cast<SharedDisplacementPage::PageSharingInfo *>(owner.info_);
        destination[i].disps = std::exchange(info->data, nullptr);
        owner = {};
        mirror(grids_[i], owner);
      }
    }
    return true;
  }

  /* Consume a detached managed High directory into independent legacy
   * owners. Transfer exclusive pages without copying and clone only
   * shared pages, preserving the entire legacy allocation extent.
   * Hidden remains separate. All allocation/refusal precedes publication.
   * No live private reader may be bound to this directory during transfer. */
  bool materialize_to_empty_legacy(MDisps *destination,
                                   const size_t count,
                                   const bool separate_hidden)
  {
    if (count != size() || (count && !destination) ||
        (destination && destination == grids_.data())) return false;
    for (size_t i = 0; i < count; ++i) {
      const auto &dst = destination[i];
      const auto &src = grids_[i];
      if (dst.disps || (dst.hidden && !separate_hidden) || dst.level != src.level ||
          dst.totdisp != src.totdisp || !matches(src, owners_[i])) return false;
    }
    std::vector<SharedDisplacementPage> copies(count);
    for (size_t i = 0; i < count; ++i) {
      const auto &src = grids_[i];
      if (!src.disps || owners_[i].is_exclusive()) continue;
      auto *raw = static_cast<float (*)[3]>(MEM_dupalloc(src.disps));
      if (!raw || !copies[i].adopt(raw, src.totdisp)) {
        MEM_SAFE_DELETE(raw);
        return false;
      }
    }
    /* Publication is intentionally non-allocating. A copied page is
     * independent of every retained snapshot; an uncopied one is exclusive. */
    for (size_t i = 0; i < count; ++i) {
      auto &owner = owners_[i];
      auto &selected = copies[i].data() ? copies[i] : owner;
      if (selected.info_) {
        BLI_assert(selected.is_exclusive());
        auto *info = const_cast<SharedDisplacementPage::PageSharingInfo *>(selected.info_);
        destination[i].disps = std::exchange(info->data, nullptr);
        selected = {};
      }
      owner = {};
      mirror(grids_[i], owner);
    }
    identity_ = next_identity();
    return true;
  }

  /* H07-C02-B: stage all shared allocations without unlinking the bound
   * native mirror. A stack can prepare every directory before committing
   * any of them. Sparse slots stay sparse; exclusive allocations move.
   * The budget covers allocated payload bytes, not control metadata. */
  /* Only after exclusive return: all payload tokens have been released.
   * Clear existing storage without constructing a replacement directory. */
  void clear_after_exclusive_return() noexcept
  {
    BLI_assert(std::all_of(owners_.begin(), owners_.end(),
                           [](const auto &owner) { return !owner.data(); }));
    owners_.clear();
    grids_.clear();
    identity_ = next_identity();
  }

  bool can_return_bound_exclusive(const MDisps *destination, size_t count) const noexcept
  {
    if (!matches_private_reader(destination, count)) return false;
    for (const auto &owner : owners_) {
      if (owner.data() && !owner.is_exclusive()) return false;
    }
    return true;
  }

  void return_bound_exclusive_prevalidated(MDisps *destination, size_t count) noexcept
  {
    BLI_assert(can_return_bound_exclusive(destination, count));
    for (size_t i = 0; i < count; ++i) {
      auto &owner = owners_[i];
      if (owner.info_) {
        auto *info = const_cast<SharedDisplacementPage::PageSharingInfo *>(owner.info_);
        destination[i].disps = std::exchange(info->data, nullptr);
        owner = {};
        mirror(grids_[i], owner);
      }
    }
    identity_ = next_identity();
  }

  class BoundLegacyHandoff {
    friend class NativeHighDirectory;
    const NativeHighDirectory *directory_ = nullptr;
    uint64_t identity_ = 0;
    std::vector<SharedDisplacementPage> copies_;

   public:
    BoundLegacyHandoff() = default;
    BoundLegacyHandoff(const BoundLegacyHandoff &) = delete;
    BoundLegacyHandoff &operator=(const BoundLegacyHandoff &) = delete;
    BoundLegacyHandoff(BoundLegacyHandoff &&) noexcept = default;
    BoundLegacyHandoff &operator=(BoundLegacyHandoff &&) noexcept = default;
  };

  bool prepare_bound_legacy(const MDisps *destination,
                            const size_t count,
                            const size_t budget,
                            size_t &r_bytes,
                            BoundLegacyHandoff &handoff) const
  {
    if (!matches_private_reader(destination, count)) {
      return false;
    }
    BoundLegacyHandoff staged;
    staged.directory_ = this;
    staged.identity_ = identity_;
    staged.copies_.resize(count);
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i) {
      if (!owners_[i].data() || owners_[i].is_exclusive()) {
        continue;
      }
      const size_t extent = MEM_allocN_len(owners_[i].data());
      if (extent > budget - bytes) {
        return false;
      }
      staged.copies_[i] = SharedDisplacementPage::copy_allocation(
          owners_[i].data(), grids_[i].totdisp);
      if (!staged.copies_[i].data()) {
        return false;
      }
      bytes += extent;
    }
    handoff = std::move(staged);
    r_bytes = bytes;
    return true;
  }

  bool can_commit_bound_legacy(const MDisps *destination,
                               const size_t count,
                               const BoundLegacyHandoff &handoff) const noexcept
  {
    if (handoff.directory_ != this || handoff.identity_ != identity_ ||
        handoff.copies_.size() != count || !matches_private_reader(destination, count)) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &copy = handoff.copies_[i];
      const auto &owner = owners_[i];
      if (copy.data()) {
        if (!owner.data() || !copy.is_exclusive() || copy.size() != owner.size()) {
          return false;
        }
      }
      else if (owner.data() && !owner.is_exclusive()) {
        return false;
      }
    }
    return true;
  }

  /* Only call after a successful whole-stack preflight under the same
   * externally serialized reader-retirement boundary. No allocation,
   * user callbacks or fallible operations occur during this publication. */
  void commit_bound_legacy_prevalidated(MDisps *destination,
                                        const size_t count,
                                        BoundLegacyHandoff &handoff) noexcept
  {
    BLI_assert(can_commit_bound_legacy(destination, count, handoff));
    for (size_t i = 0; i < count; ++i) {
      auto &owner = owners_[i];
      auto &selected = handoff.copies_[i].data() ? handoff.copies_[i] : owner;
      destination[i].disps = nullptr;
      if (selected.info_) {
        auto *info = const_cast<SharedDisplacementPage::PageSharingInfo *>(selected.info_);
        destination[i].disps = std::exchange(info->data, nullptr);
        selected = {};
      }
      owner = {};
      mirror(grids_[i], owner);
    }
    identity_ = next_identity();
    handoff.directory_ = nullptr;
  }

  /* Bind a private legacy descriptor array to this retained directory.
   * The caller must keep this owner alive and unchanged until unbinding.
   * No writer or legacy destructor may access borrowed High as owned data.
   * Hidden remains independently owned by the destination. */
  bool bind_private_reader(MDisps *destination, const size_t count) const noexcept
  {
    if (count != size() || (count && !destination) ||
        (destination && destination == grids_.data())) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &dst = destination[i];
      const auto &src = grids_[i];
      if (dst.disps || dst.level != src.level || dst.totdisp != src.totdisp ||
          !matches(src, owners_[i])) {
        return false;
      }
    }
    for (size_t i = 0; i < count; ++i) {
      mirror(destination[i], owners_[i]);
    }
    return true;
  }

  /* Validate all mirrors without modifying them. This is an ownership
   * check, not a read/write synchronization barrier. */
  bool matches_private_reader(const MDisps *destination, const size_t count) const noexcept
  {
    if (count != size() || (count && !destination) ||
        (destination && destination == grids_.data())) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      if (!matches(destination[i], owners_[i]) ||
          destination[i].level != grids_[i].level ||
          destination[i].totdisp != grids_[i].totdisp) {
        return false;
      }
    }
    return true;
  }

  /* Selected-slot witness after full binding admission by the serialized caller.
   * Check both the external DNA mirror and the private token on every retain. */
  bool matches_private_reader_slot(const MDisps *slots, size_t count, size_t index) const noexcept
  {
    return slots && slots != grids_.data() && count == size() && index < count &&
           matches(slots[index], owners_[index]) &&
           slots[index].level == grids_[index].level &&
           slots[index].totdisp == grids_[index].totdisp;
  }

  /* Unlink all borrowed pointers before ordinary descriptor destruction.
   * Refuse a changed binding without modifying any destination slot. */
  bool unbind_private_reader(MDisps *destination, const size_t count) const noexcept
  {
    if (!matches_private_reader(destination, count)) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      destination[i].disps = nullptr;
    }
    return true;
  }

  /* Recover a private reader whose metadata changed, but whose descriptor
   * allocation and extent are still proven live. Only accept slots that
   * still mirror their original owner (or have already been unlinked).
   * Never infer ownership of a foreign replacement pointer. */
  bool recover_private_reader(MDisps *destination, const size_t count) const noexcept
  {
    if (count != size() || (count && !destination) ||
        (destination && destination == grids_.data())) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      if (destination[i].disps && destination[i].disps != owners_[i].data()) {
        return false;
      }
    }
    for (size_t i = 0; i < count; ++i) {
      destination[i].disps = nullptr;
    }
    return true;
  }

  /* Prepare a legacy-owned copy for consumers that cannot retain a managed
   * directory. Stage every allocation before publishing any destination.
   * Unlike return_exclusive_legacy this preserves all existing snapshots. */
  bool copy_to_empty_legacy(MDisps *destination, const size_t count) const
  {
    if (count != size() || (count && !destination)) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto &dst = destination[i];
      const auto &src = grids_[i];
      if (dst.disps || dst.hidden || dst.level != src.level ||
          dst.totdisp != src.totdisp || !matches(src, owners_[i])) {
        return false;
      }
    }
    NativeHighDirectory candidate(count);
    for (size_t i = 0; i < count; ++i) {
      candidate.grids_[i].level = grids_[i].level;
      candidate.grids_[i].totdisp = grids_[i].totdisp;
      if (grids_[i].disps) {
        auto page = SharedDisplacementPage::copy_allocation(grids_[i].disps, grids_[i].totdisp);
        if (!page.data() ||
            !replace_prepared(candidate.grids_[i], candidate.owners_[i], std::move(page))) {
          return false;
        }
      }
    }
    return candidate.return_exclusive_legacy(destination, count);
  }

  /* Regional replacement of completed pages. Validate every destination
   * before exchanging any owner. Old pages move into the caller's staging
   * array, allowing allocation-free reverse exchange after a failed refresh.
   * Caller must exclude readers of this directory throughout publication.
   * Staging must be independent of this directory. */
  struct StagedPage {
    size_t grid;
    SharedDisplacementPage page;
  };

  bool exchange_region(std::vector<StagedPage> &staged) noexcept
  {
    for (size_t i = 0; i < staged.size(); ++i) {
      const auto &entry = staged[i];
      if (entry.grid >= size() || (i && staged[i - 1].grid >= entry.grid)) {
        return false;
      }
      const auto &grid = grids_[entry.grid];
      if (!matches(grid, owners_[entry.grid]) ||
          (entry.page.data() && entry.page.size() != grid.totdisp)) {
        return false;
      }
    }
    for (auto &entry : staged) {
      owners_[entry.grid].swap(entry.page);
      mirror(grids_[entry.grid], owners_[entry.grid]);
    }
    if (!staged.empty()) {
      identity_ = next_identity();
    }
    return true;
  }

  /* Stage independent copies of existing pages for a regional write.
   * The caller must serialize this operation and subsequent publication
   * against changes to the directory. Sparse pages remain sparse.
   * On failure neither the directory nor the caller's staging is changed. */
  bool prepare_region_write(const std::vector<size_t> &indices,
                            std::vector<StagedPage> &staged) const
  {
    for (size_t i = 0; i < indices.size(); ++i) {
      const size_t index = indices[i];
      if (index >= size() || (i && indices[i - 1] >= index) ||
          !matches(grids_[index], owners_[index])) {
        return false;
      }
    }
    std::vector<StagedPage> candidate;
    candidate.reserve(indices.size());
    for (const size_t index : indices) {
      const auto &grid = grids_[index];
      SharedDisplacementPage page;
      if (grid.disps) {
        page = SharedDisplacementPage::copy_allocation(grid.disps, grid.totdisp);
        if (!page.data()) {
          return false;
        }
      }
      candidate.push_back({index, std::move(page)});
    }
    staged.swap(candidate);
    return true;
  }

  /* Pin the expected pages until publication. Comparing the retained owners'
   * addresses avoids pointer reuse after replacement. This is a stale-binding
   * check, not a synchronization primitive: callers must still serialize
   * preparation, publication and any in-place writes. */
  struct RegionalWrite {
    struct ExpectedPage {
      size_t grid;
      SharedDisplacementPage page;
      int level;
      int samples;
    };
    std::vector<ExpectedPage> expected;
    std::vector<StagedPage> staged;
    const NativeHighDirectory *directory = nullptr;
    size_t directory_size = 0;
    uint64_t directory_identity = 0;
    bool prepared = false;
  };

  bool prepare_checked_region_write(const std::vector<size_t> &indices,
                                    RegionalWrite &transaction) const
  {
    RegionalWrite candidate;
    if (!prepare_region_write(indices, candidate.staged)) {
      return false;
    }
    candidate.directory = this;
    candidate.directory_size = size();
    candidate.directory_identity = identity_;
    candidate.prepared = true;
    candidate.expected.reserve(indices.size());
    for (const size_t index : indices) {
      candidate.expected.push_back(
          {index, owners_[index], grids_[index].level, grids_[index].totdisp});
    }
    transaction = std::move(candidate);
    return true;
  }

  /* Obtain a writable staged page, including previously sparse grids.
   * The live directory remains untouched until checked publication.
   * Callers must finish all writes before publishing and must not retain
   * the returned pointer beyond the transaction's staging interval. */
  float (*prepare_staged_write(RegionalWrite &transaction, const size_t grid))[3]
  {
    if (!transaction.prepared || transaction.directory != this ||
        transaction.directory_size != size() ||
        transaction.directory_identity != identity_ ||
        transaction.expected.size() != transaction.staged.size() || grid >= size()) {
      return nullptr;
    }
    const auto it = std::lower_bound(
        transaction.expected.begin(), transaction.expected.end(), grid,
        [](const RegionalWrite::ExpectedPage &entry, const size_t index) {
          return entry.grid < index;
        });
    if (it == transaction.expected.end() || it->grid != grid ||
        it->page.data() != owners_[grid].data() || it->level != grids_[grid].level ||
        it->samples != grids_[grid].totdisp) {
      return nullptr;
    }
    auto &entry = transaction.staged[size_t(it - transaction.expected.begin())];
    if (entry.grid != grid ||
        (entry.page.data() && entry.page.size() != it->samples)) {
      return nullptr;
    }
    if (!entry.page.data()) {
      auto candidate = SharedDisplacementPage::zeroed(it->samples);
      if (!candidate.data()) {
        return nullptr;
      }
      entry.page.swap(candidate);
    }
    return entry.page.ensure_mutable();
  }

  /* Exchange only if every pinned binding still matches. Consume the
   * expectation on success; staged retains the previous owners for rollback.
   * In-place writes and topology changes require external exclusion. */
  bool publish_checked_region_write(RegionalWrite &transaction) noexcept
  {
    if (!transaction.prepared || transaction.directory != this ||
        transaction.directory_size != size() ||
        transaction.directory_identity != identity_ ||
        transaction.expected.size() != transaction.staged.size()) {
      return false;
    }
    for (size_t i = 0; i < transaction.expected.size(); ++i) {
      const auto &entry = transaction.expected[i];
      if (entry.grid >= size() || entry.grid != transaction.staged[i].grid ||
          entry.page.data() != owners_[entry.grid].data() ||
          entry.level != grids_[entry.grid].level ||
          entry.samples != grids_[entry.grid].totdisp) {
        return false;
      }
    }
    if (!exchange_region(transaction.staged)) {
      return false;
    }
    transaction.expected.clear();
    transaction.prepared = false;
    return true;
  }

  bool replace(const size_t i, SharedDisplacementPage candidate)
  {
    if (i >= size() || !replace_prepared(grids_[i], owners_[i], std::move(candidate))) {
      return false;
    }
    identity_ = next_identity();
    return true;
  }

  /* Pointer valid only within the externally serialized write interval. */
  float (*prepare_existing_write(const size_t i))[3]
  {
    auto *data = i < size() ? ensure_mutable(grids_[i], owners_[i]) : nullptr;
    if (data) {
      identity_ = next_identity();
    }
    return data;
  }
};

/* H05A: explicit ownership adapter for detached layer descriptors.
 * The caller must exclude readers/writers and prove exclusive legacy ownership
 * before adoption. Descriptors must outlive the adapter. This is deliberately
 * not attached to live DNA layers until all legacy destruction paths migrate. */
class DetachedHighOwner {
  NativeHighDirectory directory_{0};
  MDisps *grids_ = nullptr;
  size_t count_ = 0;

  bool layout_matches() const noexcept
  {
    if (!grids_ || count_ != directory_.size()) {
      return false;
    }
    for (size_t i = 0; i < count_; ++i) {
      if (grids_[i].disps || grids_[i].level != directory_.data()[i].level ||
          grids_[i].totdisp != directory_.data()[i].totdisp) {
        return false;
      }
    }
    return true;
  }

 public:
  DetachedHighOwner() = default;
  DetachedHighOwner(const DetachedHighOwner &) = delete;
  DetachedHighOwner &operator=(const DetachedHighOwner &) = delete;

  bool adopt(MDisps *grids, const size_t count)
  {
    if (grids_ || !grids || !count) {
      return false;
    }
    if (!directory_.take_exclusive_high(grids, count, true)) {
      return false;
    }
    grids_ = grids;
    count_ = count;
    return true;
  }

  const NativeHighDirectory &directory() const { return directory_; }

  /* Bind a second detached layer to the same immutable High. Both native
   * descriptor arrays remain sparse until an explicit legacy handoff. */
  bool share_from(const DetachedHighOwner &source, MDisps *grids, const size_t count)
  {
    if (grids_ || !grids || !count || !source.grids_ || this == &source ||
        grids == source.grids_ || count != source.count_ || !source.layout_matches()) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      if (grids[i].disps || grids[i].level != source.directory_.data()[i].level ||
          grids[i].totdisp != source.directory_.data()[i].totdisp) {
        return false;
      }
    }
    NativeHighDirectory candidate(source.directory_);
    directory_ = std::move(candidate);
    grids_ = grids;
    count_ = count;
    return true;
  }

  /* Writable pages are never exposed through the sparse legacy descriptors.
   * Staging/publishing is tied to this owner and the unchanged native layout.
   * Readers retain old tokens; publication does not mutate their bytes. */
  using RegionalWrite = NativeHighDirectory::RegionalWrite;
  bool prepare_region(const std::vector<size_t> &indices, RegionalWrite &transaction) const
  {
    return layout_matches() && directory_.prepare_checked_region_write(indices, transaction);
  }
  float (*staged_write(RegionalWrite &transaction, const size_t index))[3]
  {
    return layout_matches() ? directory_.prepare_staged_write(transaction, index) : nullptr;
  }
  bool publish_region(RegionalWrite &transaction) noexcept
  {
    return layout_matches() && directory_.publish_checked_region_write(transaction);
  }

  /* Restore independent legacy ownership before handing descriptors back. */
  bool materialize()
  {
    if (!grids_) {
      return true;
    }
    if (!directory_.materialize_to_empty_legacy(grids_, count_, true)) {
      return false;
    }
    grids_ = nullptr;
    count_ = 0;
    return true;
  }

  /* Destruction discards detached High; legacy descriptors remain sparse.
   * Hidden storage is never owned by this adapter. */
  ~DetachedHighOwner() = default;
};

/* Scoped binding for a private descriptor array. The descriptor storage
 * must outlive this guard. The retained directory is independent of the
 * source directory and cannot be mutated through this guard. */
class PrivateHighReaderBinding {
  NativeHighDirectory retained_{0};
  MDisps *destination_ = nullptr;
  size_t count_ = 0;

 public:
  PrivateHighReaderBinding() = default;
  PrivateHighReaderBinding(const PrivateHighReaderBinding &) = delete;
  PrivateHighReaderBinding &operator=(const PrivateHighReaderBinding &) = delete;

  bool bind(const NativeHighDirectory &source, MDisps *destination, size_t count)
  {
    if (destination_ || !destination || !count) {
      return false;
    }
    NativeHighDirectory candidate(source);
    return bind_owned(std::move(candidate), destination, count);
  }

  /* Consume a prepared token directory rather than taking another copy of
   * its control blocks. The guard owns the attached private reader lifetime. */
  bool bind_owned(NativeHighDirectory &&candidate, MDisps *destination, size_t count)
  {
    if (destination_ || !destination || !count ||
        !candidate.bind_private_reader(destination, count)) {
      return false;
    }
    retained_ = std::move(candidate);
    destination_ = destination;
    count_ = count;
    return true;
  }

  /* Call before freeing the private legacy descriptor array. */
  bool reset() noexcept
  {
    if (!destination_) {
      return true;
    }
    if (!retained_.unbind_private_reader(destination_, count_) &&
        !retained_.recover_private_reader(destination_, count_)) {
      return false;
    }
    destination_ = nullptr;
    count_ = 0;
    retained_ = NativeHighDirectory(0);
    return true;
  }

  ~PrivateHighReaderBinding()
  {
    /* A changed binding violates the private-reader lifetime contract.
     * Do not release retained pages while raw aliases may still exist. */
    if (!reset()) {
      std::terminate();
    }
  }
};

/* H06: scoped native descriptor owner. Unlike DetachedHighOwner, slots
 * remain readable mirrors. NEVER attach to a legacy master or ordinary CoE
 * until every raw writer/destructor is excluded and independent CCG lifetime
 * is proven. The descriptor array and its extent must outlive the scope.
 * External serialization is required, including cache invalidation before
 * publishing a regional transaction. Hidden is always independently owned.
 */
class ScopedNativeHighOwner {
  enum class Mode { Empty, Writable, Reader, PendingSource, PendingChild };
  Mode mode_ = Mode::Empty;
  NativeHighDirectory directory_{0};
  MDisps *slots_ = nullptr;
  size_t count_ = 0;

  bool valid() const noexcept
  {
    return mode_ != Mode::Empty && directory_.matches_private_reader(slots_, count_);
  }

  void clear_binding() noexcept
  {
    slots_ = nullptr;
    count_ = 0;
    mode_ = Mode::Empty;
    directory_ = NativeHighDirectory(0);
  }

 public:
  bool binding_valid() const noexcept { return valid(); }
  bool writable_binding() const noexcept { return mode_ == Mode::Writable && valid(); }

  ScopedNativeHighOwner() = default;
  ScopedNativeHighOwner(const ScopedNativeHighOwner &) = delete;
  ScopedNativeHighOwner &operator=(const ScopedNativeHighOwner &) = delete;

  /* Metadata-only staging. The caller must exclude readers and writers
   * until commit; abandoning prepared storage leaves legacy pages intact. */
  bool prepare_exclusive(MDisps *slots, const size_t count, NativeHighDirectory &prepared)
  {
    return mode_ == Mode::Empty && slots && count &&
           NativeHighDirectory::prepare_exclusive_high(slots, count, true, prepared);
  }

  void commit_exclusive_prevalidated(MDisps *slots, NativeHighDirectory &prepared) noexcept
  {
    BLI_assert(mode_ == Mode::Empty);
    const size_t count = prepared.size();
    NativeHighDirectory::commit_prepared_exclusive_high(slots, prepared);
    directory_ = std::move(prepared);
    if (!directory_.bind_private_reader(slots, count)) {
      std::terminate();
    }
    slots_ = slots;
    count_ = count;
    mode_ = Mode::Writable;
  }

  /* Attach an already committed mixed directory to sparse detached slots.
   * No allocation or payload copy. Caller owns the prepared directory until
   * binding succeeds; on refusal it remains unchanged. */
  bool bind_committed_mixed(MDisps *slots, const size_t count,
                            NativeHighDirectory &prepared) noexcept
  {
    if (mode_ != Mode::Empty || !slots || !count ||
        !prepared.bind_private_reader(slots, count)) {
      return false;
    }
    directory_ = std::move(prepared);
    slots_ = slots;
    count_ = count;
    mode_ = Mode::Writable;
    return true;
  }

  /* Only a proven exclusive typed MEM owner may enter this transition.
   * All fallible allocation happens before the old pointers are consumed. */
  bool adopt_exclusive(MDisps *slots, const size_t count)
  {
    if (mode_ != Mode::Empty || !slots || !count ||
        !directory_.take_exclusive_high(slots, count, true)) {
      return false;
    }
    if (!directory_.bind_private_reader(slots, count)) {
      /* Under the external exclusion contract, layout cannot have changed.
       * Restore exclusive ownership if possible; never drop live aliases. */
      if (!directory_.return_exclusive_high(slots, count, true)) {
        std::terminate();
      }
      clear_binding();
      return false;
    }
    slots_ = slots;
    count_ = count;
    mode_ = Mode::Writable;
    return true;
  }

  /* Detached partition staging from a validated writable master. */
  bool prepare_partition(const std::vector<size_t> &first_indices,
                         const std::vector<size_t> &second_indices,
                         NativeHighDirectory &first,
                         NativeHighDirectory &second) const
  {
    return writable_binding() &&
           directory_.prepare_partition(first_indices, second_indices, first, second);
  }

  /* Validate a detached partition against the current authoritative pages.
   * This is a read-only preflight, not a promotion or retirement barrier. */
  bool partition_matches(const ScopedNativeHighOwner &first,
                         const ScopedNativeHighOwner &second,
                         const std::vector<size_t> &first_indices,
                         const std::vector<size_t> &second_indices) const
  try {
    if (!writable_binding() || &first == this || &second == this ||
        &first == &second || first.mode_ != Mode::Reader ||
        second.mode_ != Mode::Reader || !first.valid() || !second.valid() ||
        first_indices.empty() || second_indices.empty() ||
        first_indices.size() > count_ ||
        second_indices.size() != count_ - first_indices.size() ||
        first.count_ != first_indices.size() || second.count_ != second_indices.size()) {
      return false;
    }
    std::vector<unsigned char> seen(count_, 0);
    const auto check = [&](const ScopedNativeHighOwner &dst,
                           const std::vector<size_t> &indices) {
      for (size_t i = 0; i < indices.size(); ++i) {
        const size_t j = indices[i];
        if (j >= count_ || seen[j]) return false;
        const auto &src = directory_.data()[j];
        const auto &target = dst.directory_.data()[i];
        if (src.disps != target.disps || src.level != target.level ||
            src.totdisp != target.totdisp) return false;
        seen[j] = 1;
      }
      return true;
    };
    return check(first, first_indices) && check(second, second_indices);
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* P02D2: caller must retire native evaluator aliases and hold exclusive
   * structural access. Only a verified complete partition can acquire
   * writable authority. The old native slots become sparse on success.
   * Independent retained snapshots continue to pin their original pages.
   * This is a terminal handoff, not a reversible topology transaction. */
  bool commit_partition(ScopedNativeHighOwner &first,
                        ScopedNativeHighOwner &second,
                        const std::vector<size_t> &first_indices,
                        const std::vector<size_t> &second_indices)
  {
    if (!partition_matches(first, second, first_indices, second_indices)) {
      return false;
    }
    const std::less<const MDisps *> less;
    const auto overlaps = [&](const ScopedNativeHighOwner &a,
                              const ScopedNativeHighOwner &b) {
      return less(a.slots_, b.slots_ + b.count_) &&
             less(b.slots_, a.slots_ + a.count_);
    };
    if (overlaps(*this, first) || overlaps(*this, second) || overlaps(first, second)) {
      return false;
    }
    if (!reset()) {
      return false;
    }
    first.mode_ = Mode::Writable;
    second.mode_ = Mode::Writable;
    return true;
  }

  /* Shared whole-stack preflight: validate all owners before changing authority. */
  static bool partition_stack_matches(
      const std::vector<ScopedNativeHighOwner *> &sources,
      const std::vector<ScopedNativeHighOwner *> &first,
      const std::vector<ScopedNativeHighOwner *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices)
  try {
    if (sources.empty() || first.size() != sources.size() ||
        second.size() != sources.size()) return false;
    std::vector<ScopedNativeHighOwner *> all;
    const std::less<const MDisps *> less;
    for (const auto *group : {&sources, &first, &second}) {
      for (auto *owner : *group) {
        if (!owner || !owner->valid()) return false;
        for (const auto *other : all) {
          if (owner == other ||
              (less(owner->slots_, other->slots_ + other->count_) &&
               less(other->slots_, owner->slots_ + owner->count_))) return false;
        }
        all.push_back(owner);
      }
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      if (!sources[i]->partition_matches(*first[i], *second[i],
                                         first_indices, second_indices)) return false;
    }
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* P02D3: existing terminal handoff, for callers that already own the
   * complete structural boundary. */
  static bool commit_partition_stack(
      const std::vector<ScopedNativeHighOwner *> &sources,
      const std::vector<ScopedNativeHighOwner *> &first,
      const std::vector<ScopedNativeHighOwner *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices)
  {
    if (!partition_stack_matches(sources, first, second, first_indices, second_indices)) {
      return false;
    }
    for (auto *source : sources) {
      if (!source->reset()) std::terminate();
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      first[i]->mode_ = Mode::Writable;
      second[i]->mode_ = Mode::Writable;
    }
    return true;
  }

  /* P02-F4-A: reversible authority journal. All allocation and partition
   * validation precede freezing. The original owner and its exact native
   * mirror stay alive until the enclosing scene/Undo transaction succeeds.
   * Neither branch nor source is writable while pending. The caller must
   * hold exclusive structural access, retire external mutable aliases and
   * keep all layers, runtime owners and descriptor arrays alive throughout.
   * This is not a reader lease and does not journal REC or topology. */
  class PartitionJournal {
    std::vector<ScopedNativeHighOwner *> sources_, first_, second_;
    bool pending_ = false;

    void resolve(const bool publish) noexcept
    {
      if (!pending_) return;
      for (size_t i = 0; i < sources_.size(); ++i) {
        if (sources_[i]->mode_ != Mode::PendingSource ||
            first_[i]->mode_ != Mode::PendingChild ||
            second_[i]->mode_ != Mode::PendingChild ||
            !sources_[i]->valid() || !first_[i]->valid() || !second_[i]->valid()) {
          /* A structural lifetime or exclusion contract was violated. */
          std::terminate();
        }
      }
      for (size_t i = 0; i < sources_.size(); ++i) {
        sources_[i]->mode_ = publish ? Mode::Reader : Mode::Writable;
        first_[i]->mode_ = publish ? Mode::Writable : Mode::Reader;
        second_[i]->mode_ = publish ? Mode::Writable : Mode::Reader;
      }
      pending_ = false;
    }

   public:
    PartitionJournal() = default;
    PartitionJournal(const PartitionJournal &) = delete;
    PartitionJournal &operator=(const PartitionJournal &) = delete;
    ~PartitionJournal() { resolve(false); }

    bool pending() const noexcept { return pending_; }

    bool begin(std::vector<ScopedNativeHighOwner *> sources,
               std::vector<ScopedNativeHighOwner *> first,
               std::vector<ScopedNativeHighOwner *> second,
               const std::vector<size_t> &first_indices,
               const std::vector<size_t> &second_indices)
    {
      if (pending_ || !partition_stack_matches(sources, first, second,
                                              first_indices, second_indices)) {
        return false;
      }
      sources_.swap(sources);
      first_.swap(first);
      second_.swap(second);
      for (size_t i = 0; i < sources_.size(); ++i) {
        sources_[i]->mode_ = Mode::PendingSource;
        first_[i]->mode_ = Mode::PendingChild;
        second_[i]->mode_ = Mode::PendingChild;
      }
      pending_ = true;
      return true;
    }

    void rollback() noexcept { resolve(false); }

    /* The old source becomes a retained reader, not an empty legacy
     * descriptor array. Its normal owner destruction can retire it later.
     * Call only after the encompassing transaction is irrevocable. */
    void publish() noexcept { resolve(true); }
  };

  /* Consume an immutable token directory for an evaluator-owned reader. */
  bool bind_read_only(NativeHighDirectory &&candidate, MDisps *slots, const size_t count)
  {
    if (mode_ != Mode::Empty || !slots || !count ||
        !candidate.bind_private_reader(slots, count)) {
      return false;
    }
    directory_ = std::move(candidate);
    slots_ = slots;
    count_ = count;
    mode_ = Mode::Reader;
    return true;
  }

  template<typename Ledger, typename ProtectedPages>
  bool retain_separate_corner(size_t index, MDisps &destination,
                              Ledger &ledger, const ProtectedPages &protected_pages) const
  {
    if (mode_ == Mode::Empty || mode_ == Mode::PendingSource || mode_ == Mode::PendingChild ||
        !directory_.matches_private_reader_slot(slots_, count_, index)) {
      return false;
    }
    const std::less<const MDisps *> less;
    if (!less(&destination, slots_) && less(&destination, slots_ + count_)) {
      return false;
    }
    return directory_.retain_separate_corner(index, destination, ledger, protected_pages);
  }

  bool share_read_only(ScopedNativeHighOwner &reader, MDisps *slots, const size_t count) const
  {
    if (&reader == this || reader.mode_ != Mode::Empty || !valid() ||
        mode_ == Mode::PendingSource || mode_ == Mode::PendingChild || !slots ||
        count != count_) {
      return false;
    }
    /* A reader is not a writable master. Explicit read-to-read sharing is
     * allowed only through its existing immutable tokens, never by promoting
     * the destination or granting mutable page access. */
    /* Reject even all-sparse overlapping native arrays. The caller proves
     * both extents; std::less provides ordering across allocations. */
    const std::less<const MDisps *> less;
    if (less(slots, slots_ + count_) && less(slots_, slots + count)) {
      return false;
    }
    NativeHighDirectory candidate(directory_);
    return reader.bind_read_only(std::move(candidate), slots, count);
  }

  /* The caller can only edit a staged page, never the live shared pointer.
   * Keep expectations and staged owners opaque to prevent forged receipts.
   * The transaction may be abandoned without touching native descriptors. */
  class RegionalWrite {
    friend class ScopedNativeHighOwner;
    NativeHighDirectory::RegionalWrite transaction_;

   public:
    RegionalWrite() = default;
    RegionalWrite(const RegionalWrite &) = delete;
    RegionalWrite &operator=(const RegionalWrite &) = delete;
  };

  bool prepare_region(const std::vector<size_t> &indices, RegionalWrite &write) const
  {
    write.transaction_ = {};
    return mode_ == Mode::Writable && valid() &&
           directory_.prepare_checked_region_write(indices, write.transaction_);
  }

  float (*staged_write(RegionalWrite &write, const size_t index))[3]
  {
    /* Validate only the selected mirror here: prepare/publish check the
     * entire layout, avoiding quadratic scans for large dirty regions. */
    if (mode_ != Mode::Writable || index >= count_) {
      return nullptr;
    }
    const auto &native = slots_[index];
    const auto &mirror_slot = directory_.data()[index];
    if (native.disps != mirror_slot.disps || native.level != mirror_slot.level ||
        native.totdisp != mirror_slot.totdisp) {
      return nullptr;
    }
    return directory_.prepare_staged_write(write.transaction_, index);
  }

  /* Caller has retired/inactivated all readers of the writable mirror.
   * Retained independent snapshots may continue to read their old pages.
   * No allocations or callbacks after the checked exchange. */
  bool publish_region(RegionalWrite &write) noexcept
  {
    if (mode_ != Mode::Writable || !valid() ||
        !directory_.publish_checked_region_write(write.transaction_)) {
      return false;
    }
    for (const auto &entry : write.transaction_.staged) {
      slots_[entry.grid].disps = directory_.data()[entry.grid].disps;
    }
    /* Retire old pages now, except those independently pinned by readers. */
    write.transaction_.staged.clear();
    return true;
  }

  bool can_return_exclusive() const noexcept
  {
    return mode_ == Mode::Writable && directory_.can_return_bound_exclusive(slots_, count_);
  }

  void return_exclusive_prevalidated() noexcept
  {
    BLI_assert(can_return_exclusive());
    directory_.return_bound_exclusive_prevalidated(slots_, count_);
    slots_ = nullptr;
    count_ = 0;
    mode_ = Mode::Empty;
    directory_.clear_after_exclusive_return();
  }

  using StructuralHandoff = NativeHighDirectory::BoundLegacyHandoff;

  bool prepare_structural_handoff(const size_t budget,
                                  size_t &r_bytes,
                                  StructuralHandoff &handoff) const
  {
    return mode_ == Mode::Writable && valid() &&
           directory_.prepare_bound_legacy(slots_, count_, budget, r_bytes, handoff);
  }

  bool can_commit_structural_handoff(const StructuralHandoff &handoff) const noexcept
  {
    return mode_ == Mode::Writable &&
           directory_.can_commit_bound_legacy(slots_, count_, handoff);
  }

  void commit_structural_handoff_prevalidated(StructuralHandoff &handoff) noexcept
  {
    BLI_assert(can_commit_structural_handoff(handoff));
    directory_.commit_bound_legacy_prevalidated(slots_, count_, handoff);
    clear_binding();
  }

  /* A legacy writer, structural operator or persistence handoff must first
   * restore unique owners. Shared pages are copied, exclusive pages moved.
   * Refusal/exception restores the original readable mirror. */
  bool materialize()
  {
    if (mode_ == Mode::Empty) {
      return true;
    }
    if (mode_ != Mode::Writable || !directory_.unbind_private_reader(slots_, count_)) {
      return false;
    }
    const auto restore = [&]() noexcept {
      if (!directory_.bind_private_reader(slots_, count_)) {
        std::terminate();
      }
    };
    try {
      if (!directory_.materialize_to_empty_legacy(slots_, count_, true)) {
        restore();
        return false;
      }
    }
    catch (...) {
      restore();
      throw;
    }
    clear_binding();
    return true;
  }

  /* Explicit evaluated-copy handoff: a reader may become a legacy owner
   * only after its consumers have retired. Never grant mutable access to
   * a retained page; materialization copies shared allocations. */
  bool materialize_reader()
  {
    if (mode_ != Mode::Reader || !directory_.unbind_private_reader(slots_, count_)) {
      return false;
    }
    const auto restore = [&]() noexcept {
      if (!directory_.bind_private_reader(slots_, count_)) {
        std::terminate();
      }
    };
    try {
      if (!directory_.materialize_to_empty_legacy(slots_, count_, true)) {
        restore();
        return false;
      }
    }
    catch (...) {
      restore();
      throw;
    }
    clear_binding();
    return true;
  }

  /* Discard scoped High before the native legacy destructor. On the existing
   * private reader path, tolerate metadata-only drift exactly as H05 did.
   * Never recover a writable scope from a mismatched native layout. */
  bool reset() noexcept
  {
    if (mode_ == Mode::Empty) {
      return true;
    }
    if (mode_ == Mode::PendingSource || mode_ == Mode::PendingChild) {
      return false;
    }
    if (!directory_.unbind_private_reader(slots_, count_) &&
        (mode_ != Mode::Reader || !directory_.recover_private_reader(slots_, count_))) {
      return false;
    }
    clear_binding();
    return true;
  }

  ~ScopedNativeHighOwner()
  {
    if (!reset()) {
      std::terminate();
    }
  }
};


/* H07-A01: bind the H06 owner to an explicit layer identity, not merely
 * a grid address. This is a scoped, detached-layer bridge; it must not be
 * installed on a live modifier until all legacy writer paths are gated.
 * Layer and descriptor allocation must outlive the bridge. The optional
 * layer runtime slot below owns this same bridge; no global registry
 * or implicit ownership transfer on layer copies. */
template<typename Layer> class ScopedLayerHighOwner {
  ScopedNativeHighOwner owner_;
  Layer *layer_ = nullptr;
  MDisps *slots_ = nullptr;
  size_t count_ = 0;

  bool matches() const noexcept
  {
    return layer_ && layer_->disps == slots_ && layer_->grids_num > 0 &&
           size_t(layer_->grids_num) == count_;
  }

  static bool extent_valid(const Layer &layer)
  {
    return layer.disps && layer.grids_num > 0 &&
           size_t(layer.grids_num) <= MEM_allocN_len(layer.disps) / sizeof(MDisps);
  }

  void bind_identity(Layer &layer) noexcept
  {
    layer_ = &layer;
    slots_ = layer.disps;
    count_ = size_t(layer.grids_num);
  }

  void clear_identity() noexcept
  {
    layer_ = nullptr;
    slots_ = nullptr;
    count_ = 0;
  }

 public:
  bool owns_layer_identity(const Layer &layer) const noexcept
  {
    return layer_ == &layer && matches();
  }

  bool valid_layer_binding(const Layer &layer) const noexcept
  {
    return owns_layer_identity(layer) && extent_valid(layer) && owner_.binding_valid();
  }

  bool writable_layer_binding(const Layer &layer) const noexcept
  {
    return owns_layer_identity(layer) && extent_valid(layer) && owner_.writable_binding();
  }

  ScopedLayerHighOwner() = default;
  ScopedLayerHighOwner(const ScopedLayerHighOwner &) = delete;
  ScopedLayerHighOwner &operator=(const ScopedLayerHighOwner &) = delete;

  static bool adoption_extent_valid(const Layer &layer)
  {
    return extent_valid(layer);
  }

  bool prepare_detached(Layer &layer, NativeHighDirectory &prepared)
  {
    return !layer_ && extent_valid(layer) &&
           owner_.prepare_exclusive(layer.disps, size_t(layer.grids_num), prepared);
  }

  void commit_detached_prevalidated(Layer &layer, NativeHighDirectory &prepared) noexcept
  {
    BLI_assert(!layer_);
    owner_.commit_exclusive_prevalidated(layer.disps, prepared);
    bind_identity(layer);
  }

  /* Detached mixed ownership only; runtime slot publication is separate. */
  bool bind_committed_mixed(Layer &layer, NativeHighDirectory &prepared) noexcept
  {
    if (layer_ || !extent_valid(layer) ||
        !owner_.bind_committed_mixed(layer.disps, size_t(layer.grids_num), prepared)) {
      return false;
    }
    bind_identity(layer);
    return true;
  }

  bool adopt_detached(Layer &layer)
  {
    if (layer_ || !extent_valid(layer) ||
        !owner_.adopt_exclusive(layer.disps, size_t(layer.grids_num))) {
      return false;
    }
    bind_identity(layer);
    return true;
  }

  template<typename Ledger, typename ProtectedPages>
  bool retain_separate_corner(const Layer &source, size_t index, MDisps &destination,
                              Ledger &ledger, const ProtectedPages &protected_pages) const
  {
    return owns_layer_identity(source) && extent_valid(source) &&
           owner_.retain_separate_corner(index, destination, ledger, protected_pages);
  }

  bool share_detached_reader(ScopedLayerHighOwner &reader, Layer &layer) const
  {
    if (!matches() || reader.layer_ || &layer == layer_ || !extent_valid(layer) ||
        !owner_.share_read_only(reader.owner_, layer.disps, size_t(layer.grids_num))) {
      return false;
    }
    reader.bind_identity(layer);
    return true;
  }

  /* Private evaluator admission: consume an already retained directory.
   * Keep the layer identity alongside the native binding until retirement. */
  bool bind_detached_reader(NativeHighDirectory &&directory, Layer &layer)
  {
    if (layer_ || !extent_valid(layer) ||
        !owner_.bind_read_only(std::move(directory), layer.disps, size_t(layer.grids_num))) {
      return false;
    }
    bind_identity(layer);
    return true;
  }

  bool prepare_partition(const Layer &layer,
                         const std::vector<size_t> &first_indices,
                         const std::vector<size_t> &second_indices,
                         NativeHighDirectory &first,
                         NativeHighDirectory &second) const
  {
    return writable_layer_binding(layer) &&
           owner_.prepare_partition(first_indices, second_indices, first, second);
  }

  static bool commit_partition_stack(
      const std::vector<ScopedLayerHighOwner *> &sources,
      const std::vector<ScopedLayerHighOwner *> &first,
      const std::vector<ScopedLayerHighOwner *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices)
  try {
    std::vector<ScopedNativeHighOwner *> a, b, c;
    const auto collect = [](const auto &group, auto &out) {
      out.reserve(group.size());
      for (auto *owner : group) {
        if (!owner || !owner->matches() || !extent_valid(*owner->layer_)) return false;
        out.push_back(&owner->owner_);
      }
      return true;
    };
    if (!collect(sources, a) || !collect(first, b) || !collect(second, c) ||
        !ScopedNativeHighOwner::commit_partition_stack(a, b, c, first_indices, second_indices)) {
      return false;
    }
    for (auto *source : sources) source->clear_identity();
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  using PartitionJournal = ScopedNativeHighOwner::PartitionJournal;

  static bool begin_partition_journal(
      const std::vector<ScopedLayerHighOwner *> &sources,
      const std::vector<ScopedLayerHighOwner *> &first,
      const std::vector<ScopedLayerHighOwner *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      PartitionJournal &journal)
  try {
    std::vector<ScopedNativeHighOwner *> a, b, c;
    const auto collect = [](const auto &group, auto &out) {
      out.reserve(group.size());
      for (auto *owner : group) {
        if (!owner || !owner->matches() || !extent_valid(*owner->layer_)) return false;
        out.push_back(&owner->owner_);
      }
      return true;
    };
    return collect(sources, a) && collect(first, b) && collect(second, c) &&
           journal.begin(std::move(a), std::move(b), std::move(c),
                         first_indices, second_indices);
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  using RegionalWrite = ScopedNativeHighOwner::RegionalWrite;
  bool prepare_region(const std::vector<size_t> &indices, RegionalWrite &write) const
  {
    return matches() && owner_.prepare_region(indices, write);
  }
  float (*staged_write(RegionalWrite &write, size_t index))[3]
  {
    return matches() ? owner_.staged_write(write, index) : nullptr;
  }
  bool publish_region(RegionalWrite &write) noexcept
  {
    return matches() && owner_.publish_region(write);
  }

  bool materialize()
  {
    if (!layer_) return true;
    if (!matches() || !owner_.materialize()) return false;
    clear_identity();
    return true;
  }

  bool reset() noexcept
  {
    if (!layer_) return true;
    if (!matches() || !owner_.reset()) return false;
    clear_identity();
    return true;
  }

  bool materialize_reader()
  {
    if (!matches() || !owner_.materialize_reader()) {
      return false;
    }
    clear_identity();
    return true;
  }

  bool can_return_exclusive(const Layer &layer) const noexcept
  {
    return layer_ == &layer && matches() && extent_valid(layer) && owner_.can_return_exclusive();
  }

  void return_exclusive_prevalidated(Layer &layer) noexcept
  {
    BLI_assert(can_return_exclusive(layer));
    owner_.return_exclusive_prevalidated();
    clear_identity();
  }

  using StructuralHandoff = ScopedNativeHighOwner::StructuralHandoff;

  bool prepare_structural_handoff(const Layer &layer,
                                  const size_t budget,
                                  size_t &r_bytes,
                                  StructuralHandoff &handoff) const
  {
    return layer_ == &layer && matches() && extent_valid(layer) &&
           owner_.prepare_structural_handoff(budget, r_bytes, handoff);
  }

  bool can_commit_structural_handoff(const Layer &layer,
                                     const StructuralHandoff &handoff) const noexcept
  {
    return layer_ == &layer && matches() && extent_valid(layer) &&
           owner_.can_commit_structural_handoff(handoff);
  }

  void commit_structural_handoff_prevalidated(Layer &layer,
                                             StructuralHandoff &handoff) noexcept
  {
    BLI_assert(can_commit_structural_handoff(layer, handoff));
    owner_.commit_structural_handoff_prevalidated(handoff);
    clear_identity();
  }

  /* H07-B01: a structural writer must regain exclusive legacy payload
   * ownership before replacing the native descriptor directory. Readers
   * that retained earlier pages remain independent and unchanged.
   * The caller must retire writable CCG/evaluator aliases and invalidate
   * dependent caches before entering this non-atomic legacy operation. */
  bool materialize_for_structural_write()
  {
    return materialize();
  }

  /* The owner must be retired while its layer and descriptor array are
   * still alive. Explicitly refuse identity drift rather than letting a
   * destructor encounter an already-freed descriptor directory. */
  bool retire_before_descriptor_release() noexcept
  {
    return reset();
  }

  ~ScopedLayerHighOwner()
  {
    if (!reset()) std::terminate();
  }
};

/* H07-B01: the native layer owns its binding. Admission is explicit;
 * copies start with an empty slot. All transitions require exclusion
 * of concurrent descriptor mutation/retirement. */
template<typename Layer> class LayerHighRuntime {
  using Owner = ScopedLayerHighOwner<Layer>;

 public:
  static bool attached(const Layer &layer) noexcept
  {
    return layer.high_owner_runtime != nullptr;
  }

  /* Legacy structural writers must not release or replace managed mirrors.
   * This admission check is read-only and requires the caller's existing
   * serialized mutation boundary; it is not a reader-retirement barrier. */
  static bool legacy_write_allowed(const Layer &layer) noexcept
  {
    return !attached(layer);
  }

  template<typename Range> static bool legacy_stack_write_allowed(const Range &layers)
  {
    for (const Layer &layer : layers) {
      if (!legacy_write_allowed(layer)) {
        return false;
      }
    }
    return true;
  }

  static bool valid_binding(const Layer &layer) noexcept
  {
    const auto *owner = static_cast<const Owner *>(layer.high_owner_runtime);
    return owner && owner->valid_layer_binding(layer);
  }

  /* Read-only authority check: never adopts or promotes a layer. */
  static bool writable_binding(const Layer &layer) noexcept
  {
    const auto *owner = static_cast<const Owner *>(layer.high_owner_runtime);
    return owner && owner->writable_layer_binding(layer);
  }

  static bool adopt(Layer &layer)
  {
    if (attached(layer)) return false;
    auto owner = std::make_unique<Owner>();
    if (!owner->adopt_detached(layer)) return false;
    layer.high_owner_runtime = owner.release();
    return true;
  }

  /* FINAL-A01: caller must prove exclusive legacy MEM ownership and retire
   * borrowed CCG/evaluator aliases under serialized mutation. Repeated calls
   * accept only a valid writable master, never an immutable reader. */
  static bool ensure_writable_master(Layer &layer)
  {
    if (attached(layer)) {
      const auto *owner = static_cast<const Owner *>(layer.high_owner_runtime);
      return owner->writable_layer_binding(layer);
    }
    return adopt(layer);
  }

  /* Whole-stack admission under external exclusion. Existing writable
   * masters are retained; readers and aliases into legacy pages are refused.
   * No payload ownership changes until every new owner has been prepared. */
  static bool adopt_writable_stack(const std::vector<Layer *> &layers,
                                   const size_t preparation_limit = size_t(-1))
  try
  {
    struct Entry {
      Layer *layer;
      std::unique_ptr<Owner> owner;
      NativeHighDirectory prepared{0};
    };
    std::vector<Layer *> unique(layers);
    std::sort(unique.begin(), unique.end(), std::less<Layer *>{});
    if (std::find(unique.begin(), unique.end(), nullptr) != unique.end() ||
        std::adjacent_find(unique.begin(), unique.end()) != unique.end()) {
      return false;
    }
    std::vector<Layer *> directories;
    struct Page {
      const float (*address)[3];
      bool legacy;
    };
    std::vector<Page> pages;
    for (Layer *layer : layers) {
      if (!layer->disps || layer->grids_num <= 0) {
        return false;
      }
      directories.push_back(layer);
    }
    const std::less<const MDisps *> less;
    std::sort(directories.begin(), directories.end(), [&](Layer *a, Layer *b) {
      return less(a->disps, b->disps);
    });
    for (size_t i = 1; i < directories.size(); ++i) {
      const Layer &previous = *directories[i - 1];
      const auto base = reinterpret_cast<uintptr_t>(previous.disps);
      const auto next = reinterpret_cast<uintptr_t>(directories[i]->disps);
      if (next - base < uint64_t(previous.grids_num) * sizeof(MDisps)) {
        return false;
      }
    }
    for (Layer *layer : layers) {
      if (!Owner::adoption_extent_valid(*layer) ||
          (attached(*layer) && !writable_binding(*layer))) {
        return false;
      }
      for (int i = 0; i < layer->grids_num; ++i) {
        const auto &grid = layer->disps[i];
        if (!layout_valid(grid)) {
          return false;
        }
        if (grid.disps) {
          pages.push_back({grid.disps, !attached(*layer)});
        }
      }
    }
    std::sort(pages.begin(), pages.end(), [](const Page &a, const Page &b) {
      return std::less<const float (*)[3]>{}(a.address, b.address);
    });
    for (size_t i = 1; i < pages.size(); ++i) {
      if (pages[i - 1].address == pages[i].address &&
          (pages[i - 1].legacy || pages[i].legacy)) {
        return false;
      }
    }
    std::vector<Entry> staged;
    staged.reserve(layers.size());
    for (Layer *layer : layers) {
      if (attached(*layer)) {
        continue;
      }
      if (staged.size() == preparation_limit) {
        return false;
      }
      Entry entry{layer, std::make_unique<Owner>(), NativeHighDirectory(0)};
      if (!entry.owner->prepare_detached(*layer, entry.prepared)) {
        return false;
      }
      staged.push_back(std::move(entry));
    }
    for (Entry &entry : staged) {
      entry.owner->commit_detached_prevalidated(*entry.layer, entry.prepared);
    }
    for (Entry &entry : staged) {
      entry.layer->high_owner_runtime = entry.owner.release();
    }
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* Detached pair admission: allocate every runtime owner before consuming
   * any ledger entry. Caller supplies both complete child stacks, proves
   * companion provenance and excludes all readers/writers. No Main publish. */
  template<typename Ledger, typename ProtectedPages>
  static bool adopt_mixed_separate_stack(
      const std::vector<Layer *> &layers, Ledger &ledger,
      const ProtectedPages &protected_pages,
      const size_t preparation_limit = size_t(-1))
  {
    struct Entry {
      Layer *layer;
      std::unique_ptr<Owner> owner;
      NativeHighDirectory prepared{0};
    };
    std::vector<Entry> staged;
    std::vector<NativeHighDirectory::MixedSeparateEntry> transaction;
    try {
      if (layers.empty() || layers.size() > preparation_limit) return false;
      std::vector<Layer *> unique(layers);
      std::sort(unique.begin(), unique.end(), std::less<Layer *>{});
      if (std::find(unique.begin(), unique.end(), nullptr) != unique.end() ||
          std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return false;
      staged.reserve(layers.size());
      transaction.reserve(layers.size());
      for (Layer *layer : layers) {
        if (attached(*layer) || !Owner::adoption_extent_valid(*layer)) return false;
        staged.push_back({layer, std::make_unique<Owner>(), NativeHighDirectory(0)});
      }
      for (auto &entry : staged) {
        transaction.push_back({entry.layer->disps, size_t(entry.layer->grids_num),
                               &entry.prepared, {}});
      }
      if (!NativeHighDirectory::prepare_mixed_separate_stack(
              transaction, ledger, protected_pages)) return false;
    }
    catch (...) {
      return false;
    }
    if (!NativeHighDirectory::commit_mixed_separate_stack(transaction, ledger)) return false;
    /* No fallible allocation beyond this boundary. Binding refusal indicates
     * a broken exclusion/preflight contract, not a recoverable refusal. */
    for (auto &entry : staged) {
      if (!entry.owner->bind_committed_mixed(*entry.layer, entry.prepared)) std::terminate();
    }
    for (auto &entry : staged) {
      entry.layer->high_owner_runtime = entry.owner.release();
    }
    return true;
  }

  static bool bind_reader(Layer &layer, NativeHighDirectory &&directory)
  {
    if (attached(layer)) return false;
    auto owner = std::make_unique<Owner>();
    if (!owner->bind_detached_reader(std::move(directory), layer)) return false;
    layer.high_owner_runtime = owner.release();
    return true;
  }

  /* P02C2: bind two detached destinations as readers, not masters.
   * Their descriptor allocations must be independent, live and empty.
   * Source authority is retained; retiring both readers rolls back staging.
   * Caller must serialize the complete operation and descriptor lifetimes. */
  static bool bind_partition_readers(const Layer &source,
                                     Layer &first,
                                     Layer &second,
                                     const std::vector<size_t> &first_indices,
                                     const std::vector<size_t> &second_indices)
  try {
    if (&source == &first || &source == &second || &first == &second ||
        attached(first) || attached(second) || !writable_binding(source) ||
        !Owner::adoption_extent_valid(first) || !Owner::adoption_extent_valid(second)) {
      return false;
    }
    const auto overlaps = [](const Layer &a, const Layer &b) {
      const std::less<const MDisps *> less;
      return less(a.disps, b.disps + b.grids_num) &&
             less(b.disps, a.disps + a.grids_num);
    };
    if (overlaps(source, first) || overlaps(source, second) || overlaps(first, second)) {
      return false;
    }
    NativeHighDirectory a(0), b(0);
    if (!prepare_partition(source, first_indices, second_indices, a, b)) {
      return false;
    }
    auto first_owner = std::make_unique<Owner>();
    auto second_owner = std::make_unique<Owner>();
    if (!first_owner->bind_detached_reader(std::move(a), first) ||
        !second_owner->bind_detached_reader(std::move(b), second)) {
      return false;
    }
    first.high_owner_runtime = first_owner.release();
    second.high_owner_runtime = second_owner.release();
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* P02C3: bind all detached layer pairs or roll back the entire prefix.
   * All participating descriptor arrays must be independent. No promotion
   * to writable authority occurs here. */
  static bool bind_partition_reader_stack(
      const std::vector<Layer *> &sources,
      const std::vector<Layer *> &first,
      const std::vector<Layer *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      const size_t fail_before_layer = 0,
      bool *fault_reached = nullptr)
  try {
    if (fault_reached) *fault_reached = false;
    if (sources.empty() || first.size() != sources.size() ||
        second.size() != sources.size()) {
      return false;
    }
    std::vector<Layer *> all;
    for (const auto *group : {&sources, &first, &second}) {
      for (Layer *layer : *group) {
        if (!layer || !Owner::adoption_extent_valid(*layer)) return false;
        const std::less<const MDisps *> less;
        for (const Layer *other : all) {
          if (layer == other ||
              (less(layer->disps, other->disps + other->grids_num) &&
               less(other->disps, layer->disps + layer->grids_num))) return false;
        }
        all.push_back(layer);
      }
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      if (!writable_binding(*sources[i]) || attached(*first[i]) ||
          attached(*second[i])) return false;
    }
    /* Refuse every occupied destination before binding any reader. */
    for (size_t i = 0; i < sources.size(); ++i) {
      const auto empty_layout = [&](const Layer &dst, const std::vector<size_t> &indices) {
        if (size_t(dst.grids_num) != indices.size()) return false;
        for (size_t j = 0; j < indices.size(); ++j) {
          if (indices[j] >= size_t(sources[i]->grids_num)) return false;
          const MDisps &src = sources[i]->disps[indices[j]];
          const MDisps &slot = dst.disps[j];
          if (slot.disps || slot.hidden || slot.level != src.level ||
              slot.totdisp != src.totdisp) return false;
        }
        return true;
      };
      if (!empty_layout(*first[i], first_indices) ||
          !empty_layout(*second[i], second_indices)) return false;
    }
    std::vector<NativeHighDirectory> a, b;
    if (!prepare_partition_reader_directories(sources, first_indices, second_indices, a, b)) {
      return false;
    }
    size_t completed = 0;
    struct PrefixRollback {
      const std::vector<Layer *> &first;
      const std::vector<Layer *> &second;
      size_t &completed;
      bool armed = true;
      ~PrefixRollback()
      {
        if (!armed) return;
        while (completed) {
          --completed;
          if (!LayerHighRuntime::retire(*second[completed]) ||
              !LayerHighRuntime::retire(*first[completed])) std::terminate();
        }
      }
    } rollback{first, second, completed};
    for (; completed < sources.size(); ++completed) {
      if (fail_before_layer && completed + 1 == fail_before_layer) {
        if (fault_reached) *fault_reached = true;
        return false;
      }
      auto first_owner = std::make_unique<Owner>();
      auto second_owner = std::make_unique<Owner>();
      if (!first_owner->bind_detached_reader(std::move(a[completed]), *first[completed]) ||
          !second_owner->bind_detached_reader(std::move(b[completed]), *second[completed])) {
        return false;
      }
      first[completed]->high_owner_runtime = first_owner.release();
      second[completed]->high_owner_runtime = second_owner.release();
    }
    rollback.armed = false;
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* Diagnostic-only detached layer. Never insert into a DNA layer list.
   * Retirement precedes descriptor release, including exceptional exits. */
  class DetachedPartitionLayer {
    Layer layer_{};
    std::vector<MDisps> visibility_;

   public:
    DetachedPartitionLayer() = default;
    DetachedPartitionLayer(const DetachedPartitionLayer &) = delete;
    DetachedPartitionLayer &operator=(const DetachedPartitionLayer &) = delete;
    ~DetachedPartitionLayer()
    {
      if (LayerHighRuntime::attached(layer_) && !LayerHighRuntime::retire(layer_)) {
        std::terminate();
      }
      for (MDisps &slot : visibility_) {
        if (slot.hidden) MEM_delete(slot.hidden);
      }
      if (layer_.disps) MEM_delete(layer_.disps);
    }

    bool initialize(const Layer &source, const std::vector<size_t> &indices,
                    const size_t fail_before_visibility = 0)
    {
      if (layer_.disps || indices.empty() ||
          indices.size() > size_t(source.grids_num) ||
          source.grids_num <= 0) return false;
      layer_.grids_num = decltype(layer_.grids_num)(indices.size());
      layer_.disps = MEM_new_array_zeroed<MDisps>(
          indices.size(), "High detached partition slots");
      if (!layer_.disps) return false;
      if (!LayerHighRuntime::prepare_detached_partition_slots(source, indices, layer_)) {
        return false;
      }
      visibility_.resize(indices.size());
      for (size_t j = 0; j < indices.size(); ++j) {
        if (fail_before_visibility == j + 1) return false;
        const MDisps &src = source.disps[indices[j]];
        MDisps &dst = visibility_[j];
        dst.level = src.level;
        dst.totdisp = src.totdisp;
        if (!LayerHighRuntime::copy_partition_hidden(src, dst)) return false;
        if (src.hidden &&
            (dst.hidden == src.hidden ||
             MEM_allocN_len(dst.hidden) != MEM_allocN_len(src.hidden) ||
             std::memcmp(dst.hidden, src.hidden, MEM_allocN_len(src.hidden)) != 0)) {
          return false;
        }
      }
      return true;
    }

    Layer &layer() { return layer_; }
  };

  /* Deterministic failure witness for companion preparation. The detached
   * owner must release every earlier allocation on scope exit. */
  static bool probe_visibility_preparation_fault(
      const Layer &source, const std::vector<size_t> &indices, const size_t fault)
  {
    if (!fault || fault > indices.size()) return false;
    DetachedPartitionLayer control;
    if (!control.initialize(source, indices)) return false;
    DetachedPartitionLayer failed;
    return !failed.initialize(source, indices, fault);
  }

  /* Diagnostic stack owns every detached descriptor until rollback ends. */
  static bool probe_detached_partition_stack(
      const std::vector<Layer *> &sources,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      const size_t fail_after_layers = 0)
  try {
    if (sources.empty()) return false;
    std::vector<std::unique_ptr<DetachedPartitionLayer>> storage;
    std::vector<Layer *> first, second;
    first.reserve(sources.size());
    second.reserve(sources.size());
    for (Layer *source : sources) {
      if (!source || !writable_binding(*source)) return false;
      auto a = std::make_unique<DetachedPartitionLayer>();
      auto b = std::make_unique<DetachedPartitionLayer>();
      if (!a->initialize(*source, first_indices) ||
          !b->initialize(*source, second_indices)) return false;
      first.push_back(&a->layer());
      second.push_back(&b->layer());
      storage.push_back(std::move(a));
      storage.push_back(std::move(b));
    }
    /* Streaming byte fingerprint: bounded memory, not a proof of bitwise equality. */
    const auto fingerprint = [](const Layer &layer) {
      uint64_t hash = 14695981039346656037ULL;
      for (int j = 0; j < layer.grids_num; ++j) {
        const MDisps &slot = layer.disps[j];
        if (!slot.disps) continue;
        const auto *bytes = reinterpret_cast<const unsigned char *>(slot.disps);
        const size_t count = MEM_allocN_len(slot.disps);
        for (size_t k = 0; k < count; ++k) {
          hash ^= bytes[k];
          hash *= 1099511628211ULL;
        }
      }
      return hash;
    };
    struct MasterWitness {
      Layer *layer;
      const void *runtime;
      const MDisps *slots;
      std::vector<MDisps> metadata;
      uint64_t payload_hash;
    };
    std::vector<MasterWitness> witnesses;
    for (Layer *source : sources) {
      witnesses.push_back({source, source->high_owner_runtime, source->disps,
                           std::vector<MDisps>(source->disps,
                                               source->disps + source->grids_num), fingerprint(*source)});
    }
    const auto masters_unchanged = [&]() {
      for (const auto &w : witnesses) {
        if (!writable_binding(*w.layer) || w.layer->high_owner_runtime != w.runtime ||
            w.layer->disps != w.slots ||
            size_t(w.layer->grids_num) != w.metadata.size()) return false;
        for (size_t j = 0; j < w.metadata.size(); ++j) {
          const MDisps &a = w.metadata[j], &b = w.slots[j];
          if (a.disps != b.disps || a.hidden != b.hidden ||
              a.level != b.level || a.totdisp != b.totdisp) return false;
        }
        if (fingerprint(*w.layer) != w.payload_hash) return false;
      }
      return true;
    };
    /* Exercise failure during adoption, not merely after full binding. */
    if (fail_after_layers) {
      if (fail_after_layers > sources.size()) return false;
      bool fault_reached = false;
      if (bind_partition_reader_stack(
              sources, first, second, first_indices, second_indices, fail_after_layers,
              &fault_reached) || !fault_reached) {
        return false;
      }
      for (size_t i = 0; i < sources.size(); ++i) {
        if (attached(*first[i]) || attached(*second[i]) ||
            !writable_binding(*sources[i])) return false;
        for (const Layer *dst : {first[i], second[i]}) {
          for (int j = 0; j < dst->grids_num; ++j) {
            if (dst->disps[j].disps || dst->disps[j].hidden) return false;
          }
        }
      }
      return masters_unchanged();
    }
    const bool staged = probe_partition_reader_stack(
        sources, first, second, first_indices, second_indices);
    return masters_unchanged() && staged;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* F3-C: independently owned visibility companion. Keep it detached
   * from HIGH reader descriptors until their binding has been validated.
   * The caller owns the returned allocation and releases it with MEM_delete. */
  static bool copy_partition_hidden(const MDisps &source, MDisps &destination)
  {
    if (&source == &destination || destination.hidden ||
        destination.level != source.level || destination.totdisp != source.totdisp) {
      return false;
    }
    if (!source.hidden) return true;
    if (source.totdisp <= 0) return false;
    const size_t bytes = MEM_allocN_len(source.hidden);
    const size_t required = (size_t(source.totdisp) + 7) / 8;
    if (bytes < required) return false;
    destination.hidden = static_cast<decltype(destination.hidden)>(
        MEM_dupalloc(source.hidden));
    return destination.hidden != nullptr;
  }

  /* Build descriptor metadata only. The caller owns the destination array
   * and must keep it alive until every attached reader has been retired. */
  static bool prepare_detached_partition_slots(
      const Layer &source, const std::vector<size_t> &indices, Layer &destination)
  {
    if (&source == &destination || !writable_binding(source) ||
        attached(destination) || !Owner::adoption_extent_valid(destination) ||
        size_t(destination.grids_num) != indices.size()) return false;
    const std::less<const MDisps *> less;
    if (less(source.disps, destination.disps + destination.grids_num) &&
        less(destination.disps, source.disps + source.grids_num)) return false;
    for (size_t j = 0; j < indices.size(); ++j) {
      if (indices[j] >= size_t(source.grids_num) ||
          destination.disps[j].disps || destination.disps[j].hidden) return false;
    }
    for (size_t j = 0; j < indices.size(); ++j) {
      destination.disps[j].level = source.disps[indices[j]].level;
      destination.disps[j].totdisp = source.disps[indices[j]].totdisp;
    }
    return true;
  }

  /* PERF02-F2: prepare all detached directories from existing writable
   * masters. No legacy adoption, native binding or payload copy. */
  static bool prepare_partition_reader_directories(
      const std::vector<Layer *> &sources,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      std::vector<NativeHighDirectory> &first,
      std::vector<NativeHighDirectory> &second)
  try {
    if (&first == &second || sources.empty()) return false;
    std::vector<NativeHighDirectory> a, b;
    a.reserve(sources.size());
    b.reserve(sources.size());
    for (size_t i = 0; i < sources.size(); ++i) {
      Layer *source = sources[i];
      if (!source || !writable_binding(*source) ||
          std::find(sources.begin(), sources.begin() + i, source) != sources.begin() + i) {
        return false;
      }
      a.emplace_back(0);
      b.emplace_back(0);
      if (!prepare_partition(*source, first_indices, second_indices, a.back(), b.back())) {
        return false;
      }
    }
    first.swap(a);
    second.swap(b);
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* PERF02-F2/F4: reversible High-only staging witness. Caller owns detached
   * descriptors and holds structural exclusion throughout. Freeze authority
   * briefly and restore it before retiring readers; never publish here. */
  static bool probe_partition_reader_stack(
      const std::vector<Layer *> &sources,
      const std::vector<Layer *> &first,
      const std::vector<Layer *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      const size_t fail_after_layers = 0)
  {
    if (!bind_partition_reader_stack(sources, first, second, first_indices, second_indices)) {
      return false;
    }
    struct Rollback {
      const std::vector<Layer *> &first;
      const std::vector<Layer *> &second;
      ~Rollback()
      {
        for (size_t i = first.size(); i > 0; --i) {
          if (!LayerHighRuntime::retire(*second[i - 1]) ||
              !LayerHighRuntime::retire(*first[i - 1])) {
            std::terminate();
          }
        }
      }
    } rollback{first, second};
    for (size_t i = 0; i < sources.size(); ++i) {
      if (!writable_binding(*sources[i]) || !valid_binding(*first[i]) ||
          !valid_binding(*second[i]) || writable_binding(*first[i]) ||
          writable_binding(*second[i])) {
        return false;
      }
      const auto check = [&](const Layer &dst, const std::vector<size_t> &indices) {
        if (size_t(dst.grids_num) != indices.size()) return false;
        for (size_t j = 0; j < indices.size(); ++j) {
          if (indices[j] >= size_t(sources[i]->grids_num)) return false;
          const MDisps &a = sources[i]->disps[indices[j]];
          const MDisps &b = dst.disps[j];
          if (a.disps != b.disps || a.level != b.level || a.totdisp != b.totdisp) {
            return false;
          }
        }
        return true;
      };
      if (!check(*first[i], first_indices) || !check(*second[i], second_indices) ||
          (fail_after_layers && i + 1 == fail_after_layers)) {
        return false;
      }
    }
    /* Exercise the same pending authority boundary on real detached
     * partitions. The journal must be destroyed before the outer reader
     * retirement guard, including any early return. Never publish here. */
    PartitionJournal journal;
    if (!begin_partition_journal(sources, first, second, first_indices, second_indices, journal)) {
      return false;
    }
    for (const auto *group : {&sources, &first, &second}) {
      for (Layer *layer : *group) {
        if (!valid_binding(*layer) || writable_binding(*layer)) return false;
      }
    }
    journal.rollback();
    for (size_t i = 0; i < sources.size(); ++i) {
      if (!writable_binding(*sources[i]) || !valid_binding(*first[i]) ||
          !valid_binding(*second[i]) || writable_binding(*first[i]) ||
          writable_binding(*second[i])) {
        return false;
      }
    }
    return true;
  }

  using PartitionJournal = typename Owner::PartitionJournal;

  static bool begin_partition_journal(
      const std::vector<Layer *> &sources,
      const std::vector<Layer *> &first,
      const std::vector<Layer *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices,
      PartitionJournal &journal)
  try {
    std::vector<Owner *> a, b, c;
    const auto collect = [](const auto &group, auto &out) {
      out.reserve(group.size());
      for (Layer *layer : group) {
        if (!layer || !valid_binding(*layer)) return false;
        out.push_back(static_cast<Owner *>(layer->high_owner_runtime));
      }
      return true;
    };
    return collect(sources, a) && collect(first, b) && collect(second, c) &&
           Owner::begin_partition_journal(a, b, c, first_indices, second_indices, journal);
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* Terminal High-only handoff. The caller must complete all fallible
   * topology work and retire native aliases before entering this boundary. */
  static bool commit_partition_stack(
      const std::vector<Layer *> &sources,
      const std::vector<Layer *> &first,
      const std::vector<Layer *> &second,
      const std::vector<size_t> &first_indices,
      const std::vector<size_t> &second_indices)
  try {
    std::vector<Owner *> a, b, c;
    const auto collect = [](const auto &group, auto &out) {
      out.reserve(group.size());
      for (Layer *layer : group) {
        if (!layer || !valid_binding(*layer)) return false;
        out.push_back(static_cast<Owner *>(layer->high_owner_runtime));
      }
      return true;
    };
    if (!collect(sources, a) || !collect(first, b) || !collect(second, c) ||
        !Owner::commit_partition_stack(a, b, c, first_indices, second_indices)) {
      return false;
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      sources[i]->high_owner_runtime = nullptr;
      delete a[i];
    }
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* F5-C04-B2: controlled access to a selected managed corner, without
   * exposing the owner directory or granting mutable source access. */
  template<typename Ledger, typename ProtectedPages>
  static bool retain_separate_corner(const Layer &source, size_t index, MDisps &destination,
                                     Ledger &ledger, const ProtectedPages &protected_pages)
  {
    return valid_binding(source) &&
           retain_separate_corner_prevalidated(source, index, destination, ledger, protected_pages);
  }

  /* Only under the same serialized scope as one successful full layer census.
   * Each selected external mirror and destination alias is still checked. */
  template<typename Ledger, typename ProtectedPages>
  static bool retain_separate_corner_prevalidated(const Layer &source, size_t index,
                                                  MDisps &destination, Ledger &ledger,
                                                  const ProtectedPages &protected_pages)
  {
    const auto *owner = static_cast<const Owner *>(source.high_owner_runtime);
    return owner && owner->retain_separate_corner(source, index, destination, ledger, protected_pages);
  }

  static bool share_reader(const Layer &source, Layer &destination)
  {
    if (!valid_binding(source) || attached(destination)) return false;
    const auto *source_owner = static_cast<const Owner *>(source.high_owner_runtime);
    auto owner = std::make_unique<Owner>();
    if (!source_owner->share_detached_reader(*owner, destination)) return false;
    destination.high_owner_runtime = owner.release();
    return true;
  }

  /* Stage High-only partitions without changing live layer bindings. */
  static bool prepare_partition(const Layer &layer,
                                const std::vector<size_t> &first_indices,
                                const std::vector<size_t> &second_indices,
                                NativeHighDirectory &first,
                                NativeHighDirectory &second)
  {
    const auto *owner = static_cast<const Owner *>(layer.high_owner_runtime);
    return owner && owner->prepare_partition(layer, first_indices, second_indices, first, second);
  }

  using RegionalWrite = typename Owner::RegionalWrite;

  static bool prepare_region(Layer &layer,
                             const std::vector<size_t> &indices,
                             RegionalWrite &write)
  {
    auto *owner = static_cast<Owner *>(layer.high_owner_runtime);
    return owner && owner->writable_layer_binding(layer) && owner->prepare_region(indices, write);
  }

  static float (*staged_write(Layer &layer, RegionalWrite &write, size_t index))[3]
  {
    auto *owner = static_cast<Owner *>(layer.high_owner_runtime);
    return owner && owner->writable_layer_binding(layer) ? owner->staged_write(write, index) : nullptr;
  }

  static bool publish_region(Layer &layer, RegionalWrite &write) noexcept
  {
    auto *owner = static_cast<Owner *>(layer.high_owner_runtime);
    return owner && owner->writable_layer_binding(layer) && owner->publish_region(write);
  }

  static bool materialize(Layer &layer)
  {
    auto *owner = static_cast<Owner *>(layer.high_owner_runtime);
    if (!owner) return true;
    if (!owner->owns_layer_identity(layer)) return false;
    if (!owner->materialize_for_structural_write() && !owner->materialize_reader()) return false;
    layer.high_owner_runtime = nullptr;
    delete owner;
    return true;
  }

  /* Whole participating set, not a prefix of one-layer materializations.
   * Caller must retire evaluation/CCG aliases, invalidate dependent caches
   * and hold the existing serialized mutation boundary for this call and
   * subsequent legacy writes. Unattached layers are left untouched.
   * Reader attachments are refused, never implicitly promoted. */
  /* Rollback of temporary admissions only. Caller excludes readers and
   * writers throughout. Validate every participant before releasing any. */
  static bool restore_exclusive_stack(const std::vector<Layer *> &layers) noexcept
  {
    const std::less<const MDisps *> less;
    for (size_t i = 0; i < layers.size(); ++i) {
      Layer *layer = layers[i];
      if (!layer) return false;
      auto *owner = static_cast<Owner *>(layer->high_owner_runtime);
      if (!owner || !owner->can_return_exclusive(*layer)) return false;
      for (size_t j = 0; j < i; ++j) {
        const Layer *other = layers[j];
        if (layer == other || layer->high_owner_runtime == other->high_owner_runtime ||
            (layer->grids_num && other->grids_num &&
             less(layer->disps, other->disps + other->grids_num) &&
             less(other->disps, layer->disps + layer->grids_num))) return false;
      }
    }
    for (Layer *layer : layers) {
      auto *owner = static_cast<Owner *>(layer->high_owner_runtime);
      owner->return_exclusive_prevalidated(*layer);
      layer->high_owner_runtime = nullptr;
      delete owner;
    }
    return true;
  }

  static bool materialize_writable_stack(const std::vector<Layer *> &layers,
                                        const size_t copy_budget,
                                        size_t &r_copied_bytes)
  try
  {
    struct Entry {
      Layer *layer;
      Owner *owner;
      typename Owner::StructuralHandoff handoff;
    };
    std::vector<Layer *> unique(layers);
    std::sort(unique.begin(), unique.end(), std::less<Layer *>{});
    if (std::find(unique.begin(), unique.end(), nullptr) != unique.end() ||
        std::adjacent_find(unique.begin(), unique.end()) != unique.end()) {
      return false;
    }
    std::vector<Entry> staged;
    staged.reserve(layers.size());
    size_t total = 0;
    for (Layer *layer : layers) {
      auto *owner = static_cast<Owner *>(layer->high_owner_runtime);
      if (!owner) {
        continue;
      }
      Entry entry{layer, owner, {}};
      size_t bytes = 0;
      if (!owner->prepare_structural_handoff(
              *layer, copy_budget - total, bytes, entry.handoff)) {
        return false;
      }
      const std::less<const MDisps *> less;
      for (const Entry &previous : staged) {
        const Layer &other = *previous.layer;
        if (previous.owner == owner ||
            (less(layer->disps, other.disps + other.grids_num) &&
             less(other.disps, layer->disps + layer->grids_num))) {
          return false;
        }
      }
      total += bytes;
      staged.push_back(std::move(entry));
    }
    for (const Entry &entry : staged) {
      if (entry.layer->high_owner_runtime != entry.owner ||
          !entry.owner->can_commit_structural_handoff(*entry.layer, entry.handoff)) {
        return false;
      }
    }
    for (Entry &entry : staged) {
      entry.owner->commit_structural_handoff_prevalidated(*entry.layer, entry.handoff);
      entry.layer->high_owner_runtime = nullptr;
      delete entry.owner;
    }
    r_copied_bytes = total;
    return true;
  }
  catch (const std::bad_alloc &) {
    return false;
  }
  catch (const std::length_error &) {
    return false;
  }

  /* Discard a complete detached mixed stack before its ledger frees the
   * remaining companion descriptors. No live layer may enter this API.
   * Preflight every binding before unlinking any borrowed HIGH mirror. */
  template<typename Ledger>
  static bool discard_mixed_separate_stack(const std::vector<Layer *> &layers,
                                            const Ledger &ledger)
  {
    try {
      std::vector<Layer *> unique(layers);
      std::sort(unique.begin(), unique.end(), std::less<Layer *>{});
      if (unique.empty() ||
          std::find(unique.begin(), unique.end(), nullptr) != unique.end() ||
          std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return false;
      for (Layer *layer : unique) {
        if (!writable_binding(*layer) || !ledger.contains(layer) ||
            !ledger.contains(layer->disps)) return false;
        for (int i = 0; i < layer->grids_num; ++i) {
          const auto *page = layer->disps[i].disps;
          if (page && (ledger.contains(page) || ledger.contains_shared(page))) return false;
        }
      }
    }
    catch (...) {
      return false;
    }
    /* No allocation after preflight. The caller still owns the companion
     * graph and must disarm it before disposing the remaining ledger. */
    for (Layer *layer : layers) {
      if (!retire(*layer)) std::terminate();
    }
    return true;
  }

  /* Scoped diagnostic transaction: declared after the candidate ledger
   * and descriptor guards, so native mirrors are retired first. Never
   * release this guard into Main or use it for an already attached layer. */
  template<typename Ledger> class MixedSeparateDiscardScope {
    Ledger &ledger_;
    std::vector<Layer *> layers_;
    bool active_ = false;

   public:
    explicit MixedSeparateDiscardScope(Ledger &ledger) : ledger_(ledger) {}
    MixedSeparateDiscardScope(const MixedSeparateDiscardScope &) = delete;
    MixedSeparateDiscardScope &operator=(const MixedSeparateDiscardScope &) = delete;

    template<typename ProtectedPages>
    bool adopt(const std::vector<Layer *> &layers,
               const ProtectedPages &protected_pages,
               const size_t preparation_limit = size_t(-1))
    {
      if (active_) return false;
      try {
        layers_ = layers;
      }
      catch (...) {
        return false;
      }
      /* Establish cleanup provenance before ownership can change. */
      for (Layer *layer : layers_) {
        if (!layer || !ledger_.contains(layer) ||
            !ledger_.contains(layer->disps)) return false;
      }
      if (!LayerHighRuntime::adopt_mixed_separate_stack(
              layers_, ledger_, protected_pages, preparation_limit)) return false;
      active_ = true;
      return true;
    }

    bool discard() noexcept
    {
      if (!active_) return true;
      /* No allocations in destructor: adoption already proved uniqueness.
       * Recheck all bindings before retiring the first owner. */
      for (Layer *layer : layers_) {
        if (!LayerHighRuntime::writable_binding(*layer) ||
            !ledger_.contains(layer) || !ledger_.contains(layer->disps)) return false;
        for (int i = 0; i < layer->grids_num; ++i) {
          const auto *page = layer->disps[i].disps;
          if (page && (ledger_.contains(page) || ledger_.contains_shared(page))) return false;
        }
      }
      for (Layer *layer : layers_) {
        if (!LayerHighRuntime::retire(*layer)) std::terminate();
      }
      active_ = false;
      return true;
    }

    ~MixedSeparateDiscardScope() noexcept
    {
      if (!discard()) std::terminate();
    }
  };

  static bool retire(Layer &layer) noexcept
  {
    auto *owner = static_cast<Owner *>(layer.high_owner_runtime);
    if (!owner) return true;
    if (!owner->owns_layer_identity(layer) || !owner->retire_before_descriptor_release()) return false;
    layer.high_owner_runtime = nullptr;
    delete owner;
    return true;
  }
};

}  // namespace blender::bke::multires_layers::resident_high
