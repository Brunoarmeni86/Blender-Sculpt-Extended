/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP01-B0 isolated prototype. Caller serializes access; never write authority. */
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <random>
#include <vector>

class SparseSampleJournal {
  static constexpr uint64_t page_bits = 4096;
  using Page = std::array<uint64_t, page_bits / 64>;
  std::map<uint64_t, Page> pages_;
  uint64_t samples_, max_pages_, count_ = 0;
  bool valid_ = true;
 public:
  SparseSampleJournal(uint64_t samples, uint64_t max_pages)
      : samples_(samples), max_pages_(max_pages) {}
  bool mark(uint64_t i) {
    if (!valid_ || i >= samples_) { valid_ = false; return false; }
    auto it = pages_.find(i / page_bits);
    if (it == pages_.end()) {
      if (pages_.size() >= max_pages_) { valid_ = false; return false; }
      try { it = pages_.emplace(i / page_bits, Page{}).first; }
      catch (...) { valid_ = false; return false; }
    }
    auto &word = it->second[(i % page_bits) / 64];
    const uint64_t bit = uint64_t(1) << (i % 64);
    if (!(word & bit)) { word |= bit; ++count_; }
    return true;
  }
  bool contains(uint64_t i) const {
    if (i >= samples_) return false;
    auto it = pages_.find(i / page_bits);
    return it != pages_.end() && (it->second[(i % page_bits) / 64] & (uint64_t(1) << (i % 64)));
  }
  bool valid() const { return valid_; }
  uint64_t count() const { return count_; }
  uint64_t pages() const { return pages_.size(); }
  uint64_t payload_bytes() const { return pages() * sizeof(Page); }
  /* Caller must establish verified publication independently. Failure retains evidence. */
  void retire_after_verified_boundary() { pages_.clear(); count_ = 0; valid_ = true; }
};

static void check(bool ok) { if (!ok) std::abort(); }
int main() {
  { // Dense reference parity, duplicate marks and page boundaries.
    SparseSampleJournal j(65537, 17);
    std::vector<bool> dense(65537);
    std::mt19937 rng(44);
    for (int k = 0; k < 100000; ++k) { auto i = rng() % dense.size(); check(j.mark(i)); dense[i] = true; }
    uint64_t n = 0;
    for (uint64_t i = 0; i < dense.size(); ++i) { check(j.contains(i) == dense[i]); n += dense[i]; }
    check(j.count() == n && j.valid());
  }
  { // Same clustered local footprint, regardless of logical address space.
    for (uint64_t size : {25000000, 50000000, 100000000, 150000000, 300000000}) {
      SparseSampleJournal j(size, 64);
      for (uint64_t i = 8192; i < 8192 + 16384; ++i) check(j.mark(i));
      check(j.pages() == 4 && j.count() == 16384 && j.payload_bytes() == 2048);
      std::cout << size << " samples: " << j.payload_bytes() << " bitmap payload bytes\n";
    }
  }
  { // Budget refusal and out-of-range rejection are sticky, retain originals.
    SparseSampleJournal j(100000, 1);
    check(j.mark(3) && !j.mark(4096) && !j.valid());
    check(j.contains(3) && !j.mark(4) && j.count() == 1);
    j.retire_after_verified_boundary();
    check(j.valid() && j.count() == 0 && !j.contains(3));
    check(!j.mark(100000) && !j.valid());
  }
  { // Last address and duplicate marks at S300.
    SparseSampleJournal j(300000000, 2);
    check(j.mark(299999999) && j.mark(299999999) && j.count() == 1);
    check(j.contains(299999999) && !j.contains(300000000));
  }
  std::cout << "XP01-B0: 4 test groups PASS\n";
}
