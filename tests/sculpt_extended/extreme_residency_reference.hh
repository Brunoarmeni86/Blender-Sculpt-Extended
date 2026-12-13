#pragma once
// SPDX-License-Identifier: GPL-2.0-or-later
// Detached E05/E06 reference: serial ledger, one simulated device timeline.
// No GPU allocation, Blender authority, or native synchronization is implied.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <new>
#include <optional>

namespace extreme_reference {
using U = std::uint64_t;
constexpr U max_u = std::numeric_limits<U>::max();
struct Key {
  U owner, view, layout, geometry, attributes, device, region;
  bool operator==(const Key &) const = default;
};
enum class Phase { Reserved, Uploading, Ready, Retired };
struct Record {
  Key key;
  U bytes, staging, fence = 0, pins = 0;
  Phase phase = Phase::Reserved;
};
class Ledger {
  U budget_, used_ = 0, completed_ = 0, serial_ = 0;
  std::map<U, Record> records_;
  std::map<U, U> leases_;
 public:
  explicit Ledger(U budget) : budget_(budget) {}
  Ledger(const Ledger &) = delete;
  Ledger &operator=(const Ledger &) = delete;
  U used() const { return used_; }
  U completed() const { return completed_; }
  bool advance(U fence) {
    if (fence < completed_) return false;
    completed_ = fence;
    return true;
  }
  std::optional<U> reserve(Key key, U bytes, U staging) {
    if (!bytes || bytes > budget_ - used_ || staging > budget_ - used_ - bytes || serial_ == max_u)
      return {};
    const U id = serial_ + 1;
    try { records_.emplace(id, Record{key, bytes, staging}); }
    catch (const std::bad_alloc &) { return {}; }
    serial_ = id;
    used_ += bytes + staging;
    return id;
  }
  bool submit(U id, U fence) {
    auto i = records_.find(id);
    if (i == records_.end() || i->second.phase != Phase::Reserved || fence <= completed_) return false;
    i->second.fence = fence;
    i->second.phase = Phase::Uploading;
    return true;
  }
  // current must be supplied by a caller holding a real source lease in a native adapter.
  bool publish(U id, const Key &current) {
    auto i = records_.find(id);
    if (i == records_.end() || i->second.phase != Phase::Uploading || i->second.fence > completed_) return false;
    auto &r = i->second;
    used_ -= r.staging;
    r.staging = 0;
    if (!(r.key == current)) { r.phase = Phase::Retired; return false; }
    r.phase = Phase::Ready;
    return true;
  }
  std::optional<U> pin(U id, const Key &current) {
    auto i = records_.find(id);
    if (i == records_.end() || i->second.phase != Phase::Ready || !(i->second.key == current) || serial_ == max_u)
      return {};
    const U token = serial_ + 1;
    try { leases_.emplace(token, id); }
    catch (const std::bad_alloc &) { return {}; }
    serial_ = token;
    ++i->second.pins;
    return token;
  }
  // A submitted draw supplies its real last-use fence; nullopt means no GPU work.
  bool unpin(U token, std::optional<U> fence) {
    auto l = leases_.find(token);
    if (l == leases_.end()) return false;
    auto &r = records_.at(l->second);
    if (fence) r.fence = std::max(r.fence, *fence);
    --r.pins;
    leases_.erase(l);
    return true;
  }
  bool retire(U id) {
    auto i = records_.find(id);
    if (i == records_.end()) return false;
    i->second.phase = Phase::Retired;
    return true;
  }
  // Only for caller-certified discardable derived allocations. No real backing here.
  bool evict_idle(U id) {
    auto i = records_.find(id);
    if (i == records_.end()) return false;
    const auto &r = i->second;
    if (r.phase != Phase::Ready || r.pins || r.fence > completed_) return false;
    used_ -= r.bytes + r.staging;
    records_.erase(i);
    return true;
  }
  // Native caller must destroy the actual backing allocation before returning its credit.
  // This detached model has no backing object. Explicit per-ID reclamation; no global scan.
  bool reclaim(U id) {
    auto i = records_.find(id);
    if (i == records_.end()) return false;
    const auto &r = i->second;
    if (r.phase != Phase::Retired || r.pins || r.fence > completed_) return false;
    used_ -= r.bytes + r.staging;
    records_.erase(i);
    return true;
  }
};
} // namespace extreme_reference

