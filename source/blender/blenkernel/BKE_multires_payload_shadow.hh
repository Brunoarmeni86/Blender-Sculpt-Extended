/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_owner_registry.hh"
#include "BKE_multires_transaction.hh"
#include "BKE_sculpt_facesets_shared_edit.hh"

namespace blender::bke::multires_payload {
using multires_changes::Channel;
using multires_changes::ChannelMask;
using multires_changes::Revisions;
using multires_changes::bit;

/* Runtime-only identities. The native adapter must register real lifetime
 * events, never infer identity from a name, pointer, or array ordinal.
 * Coverage is an explicit caller contract; default is no covered writes.
 * This is a reference ledger, not proof of native mutation coverage. */
enum Axis : uint8_t { Content = 1, Storage = 2, Metadata = 4 };
using Axes = uint8_t;
inline constexpr Axes all_axes = Content | Storage | Metadata;
inline constexpr bool valid_axes(Axes axes)
{
  return axes && !(axes & ~all_axes);
}
struct Stamp {
  uint64_t owner = 0, payload = 0, generation = 0;
  Channel channel = Channel::Count;
  uint64_t storage = 0, metadata = 0;
};

class MutationLedger {
  const uint64_t owner_;
  ChannelMask coverage_;
  Revisions revisions_;  // Conservative union for existing ChannelPlan consumers.
  std::array<Revisions, 3> axis_revisions_{};
  std::vector<Stamp> slots_;

 public:
  explicit MutationLedger(uint64_t owner, ChannelMask coverage = 0)
      : owner_(owner), coverage_(multires_changes::valid_mask(coverage) ? coverage : 0)
  {}
  MutationLedger(const MutationLedger &) = delete;
  MutationLedger &operator=(const MutationLedger &) = delete;
  uint64_t owner() const { return owner_; }
  const Revisions &revisions() const { return revisions_; }
  const std::array<Revisions, 3> &axis_revisions() const { return axis_revisions_; }
  bool covered(ChannelMask dependencies) const
  {
    dependencies |= bit(Channel::Topology);
    return owner_ && !revisions_.exhausted &&
           multires_changes::valid_mask(dependencies) &&
           (coverage_ & dependencies) == dependencies;
  }
  Stamp lookup(uint64_t payload) const
  {
    for (const Stamp &s : slots_) {
      if (s.payload == payload) { return s; }
    }
    return {};
  }
  bool current(Stamp stamp, Axes axes = all_axes) const
  {
    if (!valid_axes(axes) || !stamp.payload || stamp.owner != owner_ || !owner_ || revisions_.exhausted) {
      return false;
    }
    const Stamp now = lookup(stamp.payload);
    return now.payload && now.channel == stamp.channel &&
           (!(axes & Content) || now.generation == stamp.generation) &&
           (!(axes & Storage) || now.storage == stamp.storage) &&
           (!(axes & Metadata) || now.metadata == stamp.metadata);
  }
  Stamp register_payload(Channel channel)
  {
    if (!owner_ || !bit(channel) || channel == Channel::Topology || revisions_.exhausted) {
      return {};
    }
    Revisions next = revisions_;
    if (!next.notify(bit(channel))) { revisions_.exhausted = true; return {}; }
    const uint64_t id = multires_owner::allocate_epoch();
    if (!id) { return {}; }
    auto next_axes = axis_revisions_;
    for (auto &axis : next_axes) {
      if (!axis.notify(bit(channel))) { revisions_.exhausted = true; return {}; }
    }
    Stamp stamp{owner_, id, 1, channel, 1, 1};
    slots_.push_back(stamp);  // Allocation before revision update.
    revisions_ = next;
    axis_revisions_ = next_axes;
    return stamp;
  }
  /* Call only after a real, serialized, confirmed mutation. Unknown writes
   * must instead invalidate coverage; notification counters never enter here.
   * For atomic publication use a preflight/no-fail adapter in T12.4. */
  bool record_committed(Stamp stamp, Axes axes = Content)
  {
    if (!current(stamp) || !valid_axes(axes)) { invalidate_unknown(); return false; }
    for (Stamp &s : slots_) {
      if (s.payload != stamp.payload) { continue; }
      Revisions next = revisions_;
      auto next_axes = axis_revisions_;
      Stamp updated = s;
      uint64_t *generations[] = {&updated.generation, &updated.storage, &updated.metadata};
      bool ok = next.notify(bit(s.channel));
      for (size_t i = 0; i < 3; ++i) {
        if (!(axes & (Axes(1) << i))) { continue; }
        if (*generations[i] == UINT64_MAX || !next_axes[i].notify(bit(s.channel))) {
          ok = false;
          break;
        }
        ++*generations[i];
      }
      if (!ok) { invalidate_unknown(); revisions_.exhausted = true; return false; }
      s = updated;
      revisions_ = next;
      axis_revisions_ = next_axes;
      return true;
    }
    return false;
  }
  /* A proven no-op is a validation, not a notification. */
  bool confirm_noop(Stamp stamp) const { return current(stamp); }
  bool retire(Stamp stamp)
  {
    if (!current(stamp)) { invalidate_unknown(); return false; }
    Revisions next = revisions_;
    auto next_axes = axis_revisions_;
    bool ok = next.notify(bit(stamp.channel));
    for (auto &axis : next_axes) { ok = axis.notify(bit(stamp.channel)) && ok; }
    if (!ok) { invalidate_unknown(); revisions_.exhausted = true; return false; }
    const auto it = std::find_if(slots_.begin(), slots_.end(),
                                 [&](const Stamp &s) { return s.payload == stamp.payload; });
    slots_.erase(it);
    revisions_ = next;
    axis_revisions_ = next_axes;
    return true;
  }
  /* Topology changes, file restore, or untracked writes invalidate all
   * stamps and revoke coverage for this ledger. Rebind a fresh owner epoch
   * only after proving lifecycle and writer coverage in the adapter. */
  void invalidate_unknown()
  {
    coverage_ = 0;
    revisions_.notify(multires_changes::all_channels);
    for (auto &axis : axis_revisions_) { axis.notify(multires_changes::all_channels); }
    slots_.clear();
  }
};

namespace fs = facesets_shared;
namespace tx = multires_transaction;
inline constexpr ChannelMask quad_dependencies =
    bit(Channel::FaceSets) | bit(Channel::Masks) | bit(Channel::Visibility) |
    bit(Channel::Topology);

/* No publish method, no native DNA access. The caller must provide
 * immutable input under its owner lock and independently prove topology
 * orientation, ordered binding and complete protection footprint.
 * Budget counts worst-case replacement payload only, not allocator overhead,
 * requests, binding copies or existing masters. */
class QuadShadow {
  fs::Transaction staged_;
  Stamp stamp_;
  Revisions initial_;
  size_t bytes_ = 0;

 public:
  size_t bytes() const { return bytes_; }
  const std::vector<fs::Delta> &deltas() const { return staged_.deltas; }
  bool current(const MutationLedger &ledger) const
  {
    return !staged_.deltas.empty() && ledger.current(stamp_) &&
           ledger.covered(quad_dependencies) &&
           initial_.matches(ledger.revisions(), quad_dependencies);
  }
  fs::Result stage(const MutationLedger &ledger,
                   Stamp stamp,
                   const std::vector<fs::Grid> &live,
                   const std::vector<int> &master_binding,
                   const std::vector<int> &observed_binding,
                   bool orientation_proven,
                   bool protection_proven,
                   const std::vector<fs::Request> &requests,
                   size_t budget)
  {
    /* A rejected restage must not leave an older proposal usable. */
    staged_ = {};
    stamp_ = {};
    initial_ = {};
    bytes_ = 0;
    if (!ledger.covered(quad_dependencies) || !ledger.current(stamp) ||
        stamp.channel != Channel::FaceSets || !orientation_proven || !protection_proven ||
        master_binding != observed_binding || live.empty() || live.front().version != 1) {
      return fs::Result::Invalid;
    }
    const Revisions initial = ledger.revisions();
    tx::ChannelPlan plan(budget, ledger.owner(), initial, bit(Channel::FaceSets),
                         quad_dependencies);
    fs::Transaction pending;
    const auto result = fs::stage_transaction(live, master_binding, stamp.generation,
                                              requests, budget, pending);
    if (result != fs::Result::Staged) { return result; }
    for (const fs::Delta &d : pending.deltas) {
      const int count = facesets_quad_v18::dense_storage_count(1, d.replacement.side);
      if (count <= 0 || !plan.reserve(Channel::FaceSets, size_t(count), sizeof(int))) {
        return fs::Result::OverBudget;
      }
    }
    if (!plan.prepared(Channel::FaceSets, true) ||
        !plan.seal(ledger.owner(), ledger.revisions(), ledger.current(stamp))) {
      return fs::Result::Invalid;
    }
    staged_ = std::move(pending);
    stamp_ = stamp;
    initial_ = initial;
    bytes_ = plan.bytes();
    return fs::Result::Staged;
  }
};
}  // namespace blender::bke::multires_payload
