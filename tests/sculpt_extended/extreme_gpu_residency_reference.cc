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

int main() {
  using namespace extreme_reference;
  Key key{1, 2, 3, 4, 5, 6, (U{1} << 53) + 99};
  Key changed = key; ++changed.geometry;
  Ledger l(100);
  auto old = l.reserve(key, 40, 10); assert(old && l.used() == 50);
  assert(l.submit(*old, 1)); assert(!l.publish(*old, key));
  assert(l.advance(1)); assert(l.publish(*old, key) && l.used() == 40);
  auto a = l.pin(*old, key), b = l.pin(*old, key); assert(a && b && *a != *b);
  assert(!l.pin(*old, changed));
  assert(!l.reserve(changed, 51, 10) && l.used() == 40);
  auto next = l.reserve(changed, 40, 10); assert(next && l.used() == 90);
  assert(l.submit(*next, 2)); assert(l.advance(2)); assert(l.publish(*next, changed));
  assert(l.used() == 80 && l.retire(*old)); assert(!l.pin(*old, key));
  assert(!l.reclaim(*old)); assert(l.unpin(*a, 5)); assert(!l.unpin(*a, 5));
  assert(l.unpin(*b, 4)); assert(!l.reclaim(*old));
  assert(l.advance(4) && !l.reclaim(*old)); assert(l.advance(5) && l.reclaim(*old));
  assert(l.used() == 40 && !l.advance(4));
  auto stale = l.reserve(key, 20, 10); assert(stale && l.submit(*stale, 6));
  assert(l.advance(6) && !l.publish(*stale, changed)); assert(l.used() == 60);
  assert(l.reclaim(*stale) && l.used() == 40);
  auto cancelled = l.reserve(changed, 20, 10); assert(cancelled && l.retire(*cancelled));
  assert(!l.submit(*cancelled, 7) && l.reclaim(*cancelled));
  auto inflight = l.reserve(changed, 20, 10); assert(inflight && l.submit(*inflight, 8));
  assert(l.retire(*inflight) && !l.reclaim(*inflight));
  assert(l.advance(8) && l.reclaim(*inflight) && l.used() == 40);
  assert(l.retire(*next) && l.reclaim(*next) && l.used() == 0);
  Ledger wide(max_u); assert(!wide.reserve(key, max_u, 1));
  auto full = wide.reserve(key, max_u - 1, 1); assert(full && wide.used() == max_u);
  assert(!wide.reserve(key, 1, 0)); assert(wide.retire(*full) && wide.reclaim(*full));
  // Repeat replacement with alternating last-use order and independent byte checks.
  for (U n = 1; n <= 2000; ++n) {
    Ledger x(2*n + 2); auto p = x.reserve(key, n, 1); assert(p);
    assert(x.submit(*p, 1) && x.advance(1) && x.publish(*p, key));
    auto pin = x.pin(*p, key); assert(pin);
    auto q = x.reserve(changed, n, 1); assert(q && x.used() == 2*n+1);
    assert(x.submit(*q, 2) && x.advance(2) && x.publish(*q, changed));
    assert(x.retire(*p) && x.unpin(*pin, n%2 ? 3 : 4));
    assert(!x.reclaim(*p) && x.used() == 2*n);
    assert(x.advance(4) && x.reclaim(*p) && x.used() == n);
    assert(x.retire(*q) && x.reclaim(*q) && x.used() == 0);
  }
  std::cout << "PASS: directed lifecycle and 2000 replacement scenarios\n";
}
