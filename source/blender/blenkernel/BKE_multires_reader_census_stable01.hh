/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_lifetime_witness.hh"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace blender::bke::multires_journal {

/* Diagnostic census of the identities captured by a native reader at its
 * binding boundary. Addresses are opaque, never dereferenced by this
 * registry. This does not pin memory, prove quiescence, or cover consumers
 * outside the registered evaluator path. A directory can be changed by
 * another writer after observation; equal receipts grant NO authority. */
class ReaderCensus {
 public:
  struct Dependencies {
    std::vector<uintptr_t> keys;
    bool complete = true;
    /* Internal lifecycle state; callers must not supply a retiring entry. */
    bool retiring = false;
    bool deferred = false;
  };
  struct Receipt {
    bool valid = false, complete = false, self = false, self_matches = false;
    uint64_t self_id = 0, sole_generation = 0;
    size_t readers = 0, active_batches = 0;
    std::vector<uint64_t> matches;
  };

 private:
  /* Binding preparation enters before reading descriptors and registers
   * while the same thread still holds the lock. */
  std::recursive_mutex mutex_;
  std::unordered_map<uint64_t,Dependencies> readers_;
  bool incomplete_ = false;
  size_t active_batches_ = 0;
  bool storing_ = false;
  static constexpr size_t reader_limit=256;
  static constexpr size_t key_limit=4u*1024u*1024u;
  size_t keys_=0;
  static void normalize(Dependencies &d)
  {
    auto &v=d.keys;
    v.erase(std::remove(v.begin(),v.end(),uintptr_t(0)),v.end());
    std::sort(v.begin(),v.end());
    v.erase(std::unique(v.begin(),v.end()),v.end());
  }
  static bool overlaps(const std::vector<uintptr_t> &a,const std::vector<uintptr_t> &b)
  {
    auto i=a.begin(),j=b.begin();
    while (i!=a.end() && j!=b.end()) {
      if (*i==*j) return true;
      if (*i<*j) ++i; else ++j;
    }
    return false;
  }

 public:
  using BindingLock = std::unique_lock<std::recursive_mutex>;

  BindingLock lock_binding()
  {
    return BindingLock(mutex_);
  }

  /* A synchronous numeric batch announces its entire lifetime under the
   * same boundary as stores. No mutex is held while its worker tasks run.
   * This is a conservative process-wide fixture exclusion, not an owner
   * lease or permission to detach an evaluator during a batch. */
  class BatchRead {
    friend class ReaderCensus;
    ReaderCensus *census_ = nullptr;
    explicit BatchRead(ReaderCensus *census) : census_(census) {}

   public:
    BatchRead() = default;
    BatchRead(const BatchRead &) = delete;
    BatchRead &operator=(const BatchRead &) = delete;
    BatchRead(BatchRead &&) = delete;
    BatchRead &operator=(BatchRead &&) = delete;
    ~BatchRead()
    {
      if (census_) {
        std::lock_guard lock(census_->mutex_);
        --census_->active_batches_;
      }
    }
  };

  [[nodiscard]] BatchRead begin_batch()
  {
    std::lock_guard lock(mutex_);
    /* The no-fail store callback must never enter numerical evaluation.
     * Abort a disposable diagnostic instead of silently admitting reentry. */
    if (storing_ || active_batches_ == std::numeric_limits<size_t>::max()) {
      std::abort();
    }
    ++active_batches_;
    return BatchRead(this);
  }

  /* A disposable store may run only while the whole registered set is
   * complete, disjoint and identical to the just-observed set (zero or
   * one generation). Never run graph evaluation inside this callback. */
  template<typename Store>
  bool store_if_disjoint(Dependencies target, uint64_t expected_generation, const Store &store)
  {
    static_assert(std::is_nothrow_invocable_r_v<bool, const Store &>);
    normalize(target);
    std::lock_guard lock(mutex_);
    if (incomplete_ || storing_ || active_batches_ != 0 || !target.complete || target.keys.empty() ||
        readers_.size() != size_t(expected_generation != 0))
    {
      return false;
    }
    if (expected_generation) {
      const auto it = readers_.find(expected_generation);
      if (it == readers_.end() || !it->second.complete ||
          overlaps(it->second.keys, target.keys))
      {
        return false;
      }
    }
    storing_ = true;
    const bool result = store();
    storing_ = false;
    return result;
  }

  uint64_t add(Dependencies d)
  {
    normalize(d);
    std::lock_guard lock(mutex_);
    if (d.retiring || d.deferred || readers_.size()>=reader_limit || d.keys.size()>key_limit-keys_) {
      incomplete_=true;
      return 0;
    }
    const size_t n=d.keys.size();
    const uint64_t id=allocate_lifetime_generation(next_lifetime_generation);
    if (!id) { incomplete_=true; return 0; }
    try {
      if (!readers_.emplace(id,std::move(d)).second) {
        incomplete_=true;
        return 0;
      }
    }
    catch (...) {
      incomplete_=true;
      return 0;
    }
    keys_+=n;
    return id;
  }
  bool update(uint64_t id,Dependencies d)
  {
    normalize(d);
    std::lock_guard lock(mutex_);
    const auto it=readers_.find(id);
    if (!id || it==readers_.end() || it->second.retiring || it->second.deferred || d.retiring || d.deferred) {
      incomplete_=true;
      return false;
    }
    const size_t other=keys_-it->second.keys.size();
    if (d.keys.size()>key_limit-other) {
      incomplete_=true;
      return false;
    }
    keys_=other+d.keys.size();
    it->second=std::move(d);
    return true;
  }
  void remove(uint64_t id)
  {
    if (!id) return;
    std::lock_guard lock(mutex_);
    const auto it=readers_.find(id);
    if (it==readers_.end() || it->second.retiring || it->second.deferred) {incomplete_=true;return;}
    keys_-=it->second.keys.size();
    readers_.erase(it);
  }

  /* GPU disposal can be queued long before its destructor runs. Keep its
   * original generation and dependencies visible but revoke completeness
   * before enqueue. Only the real retire() callback may remove it. */
  bool defer_retirement(uint64_t id)
  {
    std::lock_guard lock(mutex_);
    const auto it=readers_.find(id);
    if (!id || it==readers_.end() || it->second.retiring || it->second.deferred) {
      incomplete_=true;
      return false;
    }
    it->second.deferred=true;
    it->second.complete=false;
    return true;
  }

  /* Keep a retiring reader visible but incomplete until its destructor
   * actually finishes. Acquire the existing mutex before marking it so
   * a prior store must finish first. Do NOT hold that mutex across
   * destruction (native cleanup can acquire other locks). While the
   * callback runs even a disjoint store is refused. This does not pin the
   * evaluator object or make concurrent use/destruction legal. */
  template<typename Destroy>
  void retire(uint64_t id, const Destroy &destroy)
  {
    static_assert(std::is_nothrow_invocable_v<const Destroy &>);
    if (!id) {
      destroy();
      return;
    }
    bool marked=false;
    {
      std::lock_guard lock(mutex_);
      const auto it=readers_.find(id);
      if (it==readers_.end() || it->second.retiring) {
        incomplete_=true;
      }
      else {
        it->second.retiring=true;
        it->second.complete=false;
        marked=true;
      }
    }
    destroy();
    if (!marked) return;
    {
      std::lock_guard lock(mutex_);
      const auto it=readers_.find(id);
      if (it==readers_.end() || !it->second.retiring) {
        incomplete_=true;
        return;
      }
      keys_-=it->second.keys.size();
      readers_.erase(it);
    }
  }
  void mark_incomplete()
  {
    std::lock_guard lock(mutex_);
    incomplete_=true;
  }
  Receipt inspect(uint64_t self,Dependencies target)
  {
    normalize(target);
    std::lock_guard lock(mutex_);
    Receipt r;
    r.valid=true;
    r.complete=!incomplete_ && target.complete;
    r.self_id=self;
    r.readers=readers_.size();
    r.active_batches=active_batches_;
    if (r.readers == 1) r.sole_generation = readers_.begin()->first;
    for (const auto &entry:readers_) {
      r.complete &= entry.second.complete;
      r.self |= entry.first==self;
      if (overlaps(entry.second.keys,target.keys)) {
        r.matches.push_back(entry.first);
        r.self_matches |= entry.first==self;
      }
    }
    std::sort(r.matches.begin(),r.matches.end());
    return r;
  }
};

inline bool rc2_reader_census_enabled()
{
  static const bool enabled=[] {
    const char *v=std::getenv("BLENDER_MULTIRES_READER_CENSUS_RC2");
    return v && v[0]=='1' && v[1]=='\0';
  }();
  return enabled;
}

}  // namespace blender::bke::multires_journal

namespace blender::bke::subdiv {
/* Inert unless the existing process-startup fixture census is enabled. */
[[nodiscard]] multires_journal::ReaderCensus::BatchRead displacement_multires_fixture_batch_read();
}  // namespace blender::bke::subdiv
