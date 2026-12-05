/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_lifetime_witness.hh"

namespace blender::deg {
/* Graph-owned shadow provenance, serialized by the existing graph tagging
 * contract. Not a complete dependency closure, lifetime lease or permission
 * to skip evaluation. Count entry attempts before Set deduplication.
 * A publication token represents one synchronous root tag call, not a
 * particular ID pointer or guessed future global evaluation count. */
struct SculptPublicationRoot {
  uint64_t serial=0;
  uint32_t owner=0,source=0,member=0,target_bits=0;
  bool valid() const { return serial && owner && source && member; }
};
class SculptPublicationTrace {
  using Witness=bke::multires_journal::LifetimeWitness;
  const bool enabled_;
  Witness witness_;
  uint64_t relations_=0, group_=0, entries_=0;
  SculptPublicationRoot root_{};
  bool external_=false, mixed_=false;
  uint64_t new_token() const {
    return enabled_ ? bke::multires_journal::allocate_lifetime_generation(
                         bke::multires_journal::next_lifetime_generation) : 0;
  }
 public:
  struct Observation {
    uint64_t graph=0, relations=0, batch=0, entry_attempts=0;
    SculptPublicationRoot root{};
    bool mixed=false, external=false, complete_group=false;
    bool single_root() const {
      return graph && relations && batch && root.valid() && entry_attempts &&
             complete_group && !mixed && !external;
    }
  };
  explicit SculptPublicationTrace(bool enabled)
      :enabled_(enabled),witness_(enabled),relations_(new_token()) {}
  bool enabled() const { return enabled_; }
  auto witness() const { return witness_.observe(); }
  void relation_change() {
    if (!enabled_) return;
    relations_=new_token();
    external_=true;
    if (group_) mixed_=true;
  }
  void external_tag() {
    if (enabled_) external_=true;
  }
  bool begin_root(const SculptPublicationRoot &root,bool already_tagged) {
    if (!enabled_ || !root.valid()) return false;
    if (group_) { mixed_=true; return false; }
    if (root_.serial) mixed_=true;  // even a second write to the same Key
    if (already_tagged) external_=true;
    root_=root;
    group_=root.serial;
    return true;
  }
  void end_root(uint64_t serial) {
    if (!enabled_) return;
    if (!group_ || group_!=serial) { mixed_=true; return; }
    group_=0;
  }
  void entry_attempt() {
    if (!enabled_) return;
    if (entries_==std::numeric_limits<uint64_t>::max()) mixed_=true;
    else ++entries_;
    if (!group_) external_=true;
  }
  Observation observe(uint64_t actual_batch) const {
    const auto state=witness_.observe().lock();
    return {state && state->alive.load(std::memory_order_acquire)?state->generation:0,
            relations_,actual_batch,entries_,root_,mixed_,external_,group_==0};
  }
  void finish_evaluation() {
    if (!enabled_) return;
    /* A group spanning evaluation is never reusable in the following batch. */
    const bool unfinished=group_!=0;
    root_={};
    group_=entries_=0;
    mixed_=external_=unfinished;
  }
};
}  // namespace blender::deg
