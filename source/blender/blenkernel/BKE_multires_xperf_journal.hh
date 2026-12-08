/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <utility>

namespace blender::bke::xperf {
/* Experimental shadow only. Caller serializes access and independently proves
 * writer coverage and retirement. Neither equal bits nor a ticket grants authority. */
struct Ticket {
  uint64_t owner = 0, view = 0, publication = 0;
  int level = 0, grids = 0, area = 0;
  bool valid() const { return owner && view && publication && level > 0 && grids > 0 && area > 0; }
  bool layout(const Ticket &b) const {
    return owner == b.owner && view == b.view && level == b.level && grids == b.grids && area == b.area;
  }
  bool operator==(const Ticket &b) const { return layout(b) && publication == b.publication; }
};
enum class Boundary { FailedOrPartial, VerifiedFull };
class Journal {
  static constexpr uint64_t words_per_page = 64;
  using Page = std::array<uint64_t, words_per_page>;
  Ticket ticket_{};
  std::unique_ptr<uint32_t[]> slots_, active_;
  std::unique_ptr<Page[]> pages_;
  uint64_t samples_ = 0, logical_ = 0, capacity_ = 0, used_ = 0, bytes_ = 0;
  bool valid_ = false;
  Page &acquire(uint64_t page) {
    if (!slots_[page]) {
      pages_[used_].fill(0);
      active_[used_] = uint32_t(page);
      slots_[page] = uint32_t(++used_);
    }
    return pages_[slots_[page] - 1];
  }
 public:
  Journal() = default;
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;
  Journal(Journal &&) = delete;
  Journal &operator=(Journal &&) = delete;
  /* Fixed arrays; no allocation after successful bind. Budget covers requested
   * array bytes, not allocator bookkeeping, object size or process RSS.
   * fail_at is for isolated tests only (1..3); zero disables injection. */
  bool bind(const Ticket &t, uint64_t budget, uint64_t page_cap, int fail_at = 0) {
    if (slots_ || !t.valid() || !page_cap) return false;
    const uint64_t samples = uint64_t(t.grids) * uint64_t(t.area);
    const uint64_t logical = (samples - 1) / 4096 + 1;
    if (logical >= std::numeric_limits<uint32_t>::max() || page_cap > logical) return false;
    const uint64_t dir = logical * sizeof(uint32_t);
    const uint64_t per = sizeof(Page) + sizeof(uint32_t);
    if (budget < dir || page_cap > (budget - dir) / per) return false;
    const uint64_t bytes = dir + page_cap * per;
    if (bytes > std::numeric_limits<size_t>::max()) return false;
    std::unique_ptr<uint32_t[]> slots(fail_at == 1 ? nullptr : new(std::nothrow) uint32_t[size_t(logical)]());
    if (!slots) return false;
    std::unique_ptr<uint32_t[]> active(fail_at == 2 ? nullptr : new(std::nothrow) uint32_t[size_t(page_cap)]);
    if (!active) return false;
    std::unique_ptr<Page[]> pages(fail_at == 3 ? nullptr : new(std::nothrow) Page[size_t(page_cap)]);
    if (!pages) return false;
    slots_ = std::move(slots); active_ = std::move(active); pages_ = std::move(pages);
    ticket_ = t; samples_ = samples; logical_ = logical; capacity_ = page_cap; bytes_ = bytes; valid_ = true;
    return true;
  }
  bool valid() const { return valid_; }
  uint64_t bytes() const { return bytes_; }
  uint64_t active_pages() const { return used_; }
  uint64_t word_count() const { return samples_ ? (samples_ - 1) / 64 + 1 : 0; }
  uint64_t word(uint64_t i) const {
    if (i >= word_count()) return 0;
    uint32_t s = slots_[i / words_per_page];
    return s ? pages_[s - 1][i % words_per_page] : 0;
  }
  void invalidate() { valid_ = false; }
  bool mark_word(const Ticket &t, uint64_t i, uint64_t mask) {
    if (!valid_ || !(t == ticket_)) return false;
    if (i >= word_count() || (i == word_count() - 1 && samples_ % 64 &&
                             (mask >> (samples_ % 64)))) { invalidate(); return false; }
    if (!mask) return true;
    uint64_t p = i / words_per_page;
    if (!slots_[p] && used_ == capacity_) { invalidate(); return false; }
    acquire(p)[i % words_per_page] |= mask;
    return true;
  }
  /* Preflight all incoming pages before OR. No allocation, no partial merge.
   * Source is a quiescent same-ticket private journal; no aliasing across threads. */
  bool merge(const Journal &source) {
    if (!valid_ || !source.valid_ || !(ticket_ == source.ticket_)) return false;
    uint64_t needed = 0;
    for (uint64_t i = 0; i < source.used_; ++i) needed += !slots_[source.active_[i]];
    if (needed > capacity_ - used_) { invalidate(); return false; }
    for (uint64_t i = 0; i < source.used_; ++i) {
      const uint64_t p = source.active_[i];
      Page &dst = acquire(p);
      const Page &src = source.pages_[source.slots_[p] - 1];
      for (uint64_t w = 0; w < words_per_page; ++w) dst[w] |= src[w];
    }
    return true;
  }
  /* Only independently witnessed full publication may retire evidence.
   * Rebinding a different layout requires a new object at a quiescent boundary. */
  bool retire(const Ticket &next, Boundary evidence) {
    if (!slots_ || evidence != Boundary::VerifiedFull || !next.valid() || !ticket_.layout(next) ||
        ticket_.publication == std::numeric_limits<uint64_t>::max() ||
        next.publication != ticket_.publication + 1) return false;
    for (uint64_t i = 0; i < used_; ++i) slots_[active_[i]] = 0;
    used_ = 0; ticket_ = next; valid_ = true;
    return true;
  }
};
} // namespace blender::bke::xperf
