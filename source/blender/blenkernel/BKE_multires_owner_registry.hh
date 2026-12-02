/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_change_contract.hh"
#include "BKE_multires_domain.hh"
#include <atomic>
#include <limits>

namespace blender::bke::multires_owner {

/* Identity of the original object, its original mesh and modifier stack
 * entry. These are session identifiers, never serialized owner epochs. */
struct Key {
  uint64_t object = 0, mesh = 0;
  int modifier = 0;
  constexpr bool valid() const { return object && mesh && modifier > 0; }
  constexpr bool operator==(const Key &b) const
  {
    return object == b.object && mesh == b.mesh && modifier == b.modifier;
  }
};

/* Never wrap or reuse an epoch in this process, even on Undo/new session. */
inline std::atomic<uint64_t> next_epoch{1};
inline uint64_t allocate_epoch()
{
  uint64_t n = next_epoch.load(std::memory_order_relaxed);
  while (n && n != std::numeric_limits<uint64_t>::max()) {
    if (next_epoch.compare_exchange_weak(n, n+1, std::memory_order_relaxed)) { return n; }
  }
  return 0;
}

/* Session-owned notification accumulator. PBVH counters may restart on
 * rebuild. Invalidate conservatively at view retirement/replacement.
 * Not an authoritative persistent data revision: external edits and
 * memfile decode are not yet all covered. Never grant cache reuse. */
class Ledger {
  using Revisions = multires_changes::Revisions;
  Key key_;
  uint64_t epoch_ = 0, view_ = 0;
  Revisions observed_, accumulated_;

 public:
  Ledger() = default;
  Ledger(const Ledger &) = delete;
  Ledger &operator=(const Ledger &) = delete;
  const Key &key() const { return key_; }
  uint64_t epoch() const { return epoch_; }
  uint64_t view() const { return view_; }
  const Revisions &notifications() const { return accumulated_; }
  bool bind(Key key)
  {
    if (key.valid() && key == key_ && epoch_) { return true; }
    view_ = 0;
    observed_ = {};
    accumulated_ = {};
    key_ = key;
    epoch_ = key.valid() ? allocate_epoch() : 0;
    return epoch_ != 0;
  }
  bool attach(const Revisions &initial)
  {
    if (!epoch_ || view_) { return false; }
    view_ = allocate_epoch();
    observed_ = initial;
    /* A new view cannot prove the persistent values were unchanged. */
    if (!view_ || initial.exhausted ||
        !accumulated_.notify(multires_changes::all_channels)) {
      accumulated_.exhausted = true;
      return false;
    }
    return true;
  }
  bool observe(uint64_t view, const Revisions &now)
  {
    using namespace multires_changes;
    if (!epoch_ || !view || view != view_ || accumulated_.exhausted) { return false; }
    if (now.exhausted) { accumulated_.exhausted = true; return false; }
    ChannelMask changed = 0;
    for (size_t i=0; i<channel_count; ++i) {
      if (now.channel[i] < observed_.channel[i]) {
        /* Counter rollback without a retirement event is not a valid view. */
        accumulated_.exhausted = true;
        return false;
      }
      if (now.channel[i] != observed_.channel[i]) { changed |= ChannelMask(1)<<i; }
    }
    if (!accumulated_.notify(changed)) { return false; }
    observed_ = now;
    return true;
  }
  void retire()
  {
    if (view_) {
      accumulated_.notify(multires_changes::all_channels);
      view_ = 0;
      observed_ = {};
    }
  }
};

/* Read-only payload inventory. Layout describes logical sample ownership;
 * bytes describe payload, excluding descriptor/allocator overhead. Unknown
 * schemas remain opaque. Inventory is not authorization to write. */
enum class Layout : uint8_t { Vertices, Polygons, Points, Cells, PointBits, Opaque };
struct Descriptor {
  multires_changes::Channel channel;
  Layout layout;
  int level;
  uint64_t sites;
  uint64_t bytes;
  bool materialized;
};
inline constexpr bool descriptor_valid(const Descriptor &d)
{
  using multires_changes::Channel;
  if (!multires_changes::valid_channel(d.channel) || (!d.materialized && d.bytes != 0)) {
    return false;
  }
  switch (d.layout) {
    case Layout::Vertices:
      if (d.channel != Channel::Positions && d.channel != Channel::Masks &&
          d.channel != Channel::Colors && d.channel != Channel::Visibility) { return false; }
      break;
    case Layout::Polygons:
      if (d.channel != Channel::FaceSets && d.channel != Channel::Visibility) { return false; }
      break;
    case Layout::Points:
      if (d.channel == Channel::Topology || d.channel == Channel::Visibility) { return false; }
      break;
    case Layout::Cells:
      if (d.channel != Channel::FaceSets) { return false; }
      break;
    case Layout::PointBits:
      if (d.channel != Channel::Visibility) { return false; }
      break;
    default: return false;
  }
  if (d.layout == Layout::Vertices || d.layout == Layout::Polygons) {
    if (d.level != 0) { return false; }
  }
  else {
    const int side = multires_domain::side(d.level);
    if (!side) { return false; }
    const uint64_t width = d.layout == Layout::Cells ? side-1 : side;
    if (d.sites != width*width) { return false; }
  }
  if (d.layout == Layout::PointBits) {
    return d.channel == Channel::Visibility &&
           (!d.materialized || d.bytes == (d.sites/8 + uint64_t(d.sites%8 != 0)));
  }
  uint64_t width = 0;
  switch (d.channel) {
    case Channel::Positions: width=3*sizeof(float); break;
    case Channel::Colors: width=4*sizeof(float); break;
    case Channel::Masks: width=sizeof(float); break;
    case Channel::FaceSets: width=sizeof(int); break;
    case Channel::Visibility: width=1; break;
    default: return false;
  }
  return !d.materialized ||
         (d.sites <= std::numeric_limits<uint64_t>::max()/width && d.bytes == d.sites*width);
}
enum class Binding : uint8_t { LegacyAbsent, Matched, Mismatch };
struct Inventory {
  Binding binding = Binding::LegacyAbsent;
  std::array<uint64_t,multires_changes::channel_count> bytes{}, descriptors{}, materialized{};
  uint64_t rejected = 0;
  bool add(const Descriptor &d)
  {
    if (!descriptor_valid(d)) { ++rejected; return false; }
    const size_t i = size_t(d.channel);
    if (bytes[i] > std::numeric_limits<uint64_t>::max()-d.bytes ||
        descriptors[i] == std::numeric_limits<uint64_t>::max() ||
        (d.materialized && materialized[i] == std::numeric_limits<uint64_t>::max())) {
      ++rejected;
      return false;
    }
    bytes[i] += d.bytes; ++descriptors[i]; materialized[i] += d.materialized;
    return true;
  }
};
}  // namespace blender::bke::multires_owner
