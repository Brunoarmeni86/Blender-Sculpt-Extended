/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <tuple>
#include <utility>
#include <vector>

namespace blender::bke::multires_journal {

/* R4.1 scratch fixture primitive. Fixed-size existing byte pages only.
 * Caller must hold a quiescent exclusive boundary for every supplied page,
 * prove the independent closure and enforce native format/ownership.
 * No native ID, allocator, epoch publication or quarantine authority. */
enum class RecoveryDomain : uint8_t {
  Displacement, SculptLayer, Color, Mask, FaceSet, Visibility, BaseMask
};
struct RecoveryPageKey {
  RecoveryDomain domain{};
  uint64_t channel = 0, page = 0;
  auto order() const { return std::make_tuple(domain, channel, page); }
  bool operator==(const RecoveryPageKey &b) const { return order() == b.order(); }
  bool operator<(const RecoveryPageKey &b) const { return order() < b.order(); }
};
struct RecoveryScope {
  uint64_t owner = 0, modifier = 0, topology = 0, layout = 0;
  bool valid() const { return owner && modifier && topology && layout; }
  bool operator==(const RecoveryScope &b) const {
    return std::tie(owner,modifier,topology,layout) ==
           std::tie(b.owner,b.modifier,b.topology,b.layout);
  }
};
struct RecoveryPageView {
  RecoveryPageKey key;
  uint64_t generation = 0;
  unsigned char *data = nullptr;
  size_t bytes = 0;
};
struct RecoveryPageInput {
  RecoveryPageView live;
  const unsigned char *candidate = nullptr;
  const unsigned char *independent = nullptr;
  size_t candidate_bytes = 0, independent_bytes = 0;
};
enum class MultiRecoveryResult { Refused, Committed, RolledBack, Fatal };

class MultiChannelRecoveryStage {
  struct Page {
    RecoveryPageKey key;
    uint64_t generation;
    std::vector<unsigned char> original, candidate;
  };
  RecoveryScope scope_{};
  std::vector<Page> pages_;
  bool ready_ = false, fatal_ = false;
  size_t payload_ = 0;
  static bool valid_view(const RecoveryPageView &p) {
    return p.generation && p.generation!=std::numeric_limits<uint64_t>::max() &&
           p.data && p.bytes &&
           p.bytes <= std::numeric_limits<uintptr_t>::max() -
                          reinterpret_cast<uintptr_t>(p.data) &&
           static_cast<unsigned>(p.key.domain) <= static_cast<unsigned>(RecoveryDomain::BaseMask);
  }
  /* Detect obvious aliasing of supposedly independent byte witnesses.
   * Non-overlap is necessary, never sufficient for independence. */
  static bool independent_ranges(const unsigned char *a,const unsigned char *b,size_t n)
  {
    if (!a || !b || !n) return false;
    const auto x=reinterpret_cast<uintptr_t>(a),y=reinterpret_cast<uintptr_t>(b);
    const auto limit=std::numeric_limits<uintptr_t>::max();
    return n<=limit-x && n<=limit-y && (x+n<=y || y+n<=x);
  }
  static bool disjoint(const std::vector<RecoveryPageView> &views) {
    std::vector<std::pair<uintptr_t,uintptr_t>> ranges;
    ranges.reserve(views.size());
    for (const auto &v : views) {
      if (!valid_view(v)) return false;
      const auto a = reinterpret_cast<uintptr_t>(v.data);
      ranges.emplace_back(a, a+v.bytes);
    }
    std::sort(ranges.begin(), ranges.end());
    for (size_t i=1;i<ranges.size();++i)
      if (ranges[i-1].second>ranges[i].first) return false;
    return true;
  }
 public:
  static constexpr size_t max_payload = size_t(128)*1024*1024;
  static constexpr size_t max_pages = 65536;
  size_t payload_bytes() const { return payload_; }
  size_t page_count() const { return pages_.size(); }
  bool fatal() const { return fatal_; }

  /* Required keys are an externally derived independent closure; equality
   * detects missing/extra pages, not an omitted native writer. No whole mesh
   * allocation. Original/candidate are owned; no live pointer retained. */
  bool prepare(const RecoveryScope &scope,
               std::vector<RecoveryPageKey> required,
               std::vector<RecoveryPageInput> inputs,
               size_t budget=max_payload)
  {
    if (fatal_) return false;
    ready_=false; pages_.clear(); payload_=0;
    if (!scope.valid() || required.empty() || required.size()!=inputs.size() ||
        required.size()>max_pages || !budget || budget>max_payload) return false;
    std::sort(required.begin(),required.end());
    std::sort(inputs.begin(),inputs.end(),[](const auto &a,const auto &b){
      return a.live.key<b.live.key;
    });
    try {
    std::vector<RecoveryPageView> views;
    views.reserve(inputs.size());
    size_t bytes=0;
    for (size_t i=0;i<inputs.size();++i) {
      const auto &p=inputs[i];
      if (!(p.live.key==required[i]) || (i && required[i]==required[i-1]) ||
          !valid_view(p.live) || !p.candidate || !p.independent ||
          p.candidate_bytes!=p.live.bytes || p.independent_bytes!=p.live.bytes ||
          p.live.bytes>(budget-bytes)/2 ||
          !independent_ranges(p.candidate,p.independent,p.live.bytes) ||
          !independent_ranges(p.live.data,p.independent,p.live.bytes) ||
          !independent_ranges(p.live.data,p.candidate,p.live.bytes)) return false;
      bytes+=2*p.live.bytes;
      views.push_back(p.live);
    }
    if (!disjoint(views)) return false;
    std::vector<Page> staged;
      staged.reserve(inputs.size());
      for (const auto &p:inputs) {
        const auto n=p.live.bytes;
        if (std::memcmp(p.candidate,p.independent,n)!=0) return false;
        staged.push_back({p.live.key,p.live.generation,
                          {p.live.data,p.live.data+n},
                          {p.candidate,p.candidate+n}});
      }
    pages_=std::move(staged); scope_=scope; payload_=bytes; ready_=true;
    return true;
    }
    catch (...) { return false; }
  }

  /* No storage allocation, lookups or callbacks after first write.
   * Resolve all pages under caller's existing boundary, then revalidate
   * original bytes + generation. This does not publish native epochs.
   * Fault switches are fixture-only, used to prove rollback/evidence. */
  MultiRecoveryResult commit(const RecoveryScope &scope,
                             std::vector<RecoveryPageView> live,
                             size_t fail_after=0, bool fail_restore=false)
  {
    if (!ready_) return MultiRecoveryResult::Refused;
    ready_=false;
    if (!(scope==scope_) || live.size()!=pages_.size()) return MultiRecoveryResult::Refused;
    std::sort(live.begin(),live.end(),[](const auto &a,const auto &b){return a.key<b.key;});
    try {
      if (!disjoint(live)) return MultiRecoveryResult::Refused;
    }
    catch (...) { return MultiRecoveryResult::Refused; }
    for (size_t i=0;i<live.size();++i) {
      const auto &v=live[i]; const auto &p=pages_[i];
      if (!(v.key==p.key) || v.generation!=p.generation || v.bytes!=p.original.size() ||
          std::memcmp(v.data,p.original.data(),v.bytes)!=0)
        return MultiRecoveryResult::Refused;
    }
    size_t written=0;
    bool ok=true;
    for (size_t i=0;i<live.size();++i) {
      std::memcpy(live[i].data,pages_[i].candidate.data(),live[i].bytes);
      ++written;
      if (fail_after==written) { ok=false; break; }
    }
    if (ok) {
      for (size_t i=0;i<live.size();++i)
        if (std::memcmp(live[i].data,pages_[i].candidate.data(),live[i].bytes)!=0) ok=false;
    }
    if (ok) return MultiRecoveryResult::Committed;
    for (size_t i=0;i<written;++i) {
      if (fail_restore && i==0) continue;
      std::memcpy(live[i].data,pages_[i].original.data(),live[i].bytes);
    }
    for (size_t i=0;i<live.size();++i) {
      if (std::memcmp(live[i].data,pages_[i].original.data(),live[i].bytes)!=0) {
        fatal_=true; return MultiRecoveryResult::Fatal;
      }
    }
    return MultiRecoveryResult::RolledBack;
  }

  /* Read-only owned bytes survive the scratch fixture. No live addresses.
   * Caller must retain/quarantine on fatal; this is not native recovery. */
  template<typename Inspect> bool inspect_fatal(const Inspect &inspect) const {
    if (!fatal_) return false;
    for (const auto &p:pages_)
      inspect(scope_,p.key,p.generation,p.original,p.candidate);
    return true;
  }
};
}  // namespace blender::bke::multires_journal
