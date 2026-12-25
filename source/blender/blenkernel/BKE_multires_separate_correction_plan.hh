/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_layer_residual_stable01.hh"
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace blender::bke::multires_layer_residual {

/* Detached record partition, not a topology transaction. Both destinations
 * must form a disjoint, complete partition of persistent source corners.
 * A record whose High, native frame or weighted response changes requires
 * a separate numeric proposal; no silent folding, dropping or rebinding. */
struct SeparateCorrectionPlan {
  CorrectionState first;
  CorrectionState second;
  std::vector<ResidualKey> first_rebase;
  std::vector<ResidualKey> second_rebase;
};

/* Sort private ID inventories and prove exact two-way coverage. No mesh
 * or modifier data is touched. A face-less subset is outside this contract. */
inline bool separate_corner_partition_valid(std::vector<int> &source,
                                            std::vector<int> &first,
                                            std::vector<int> &second)
{
  if (first.empty() || second.empty() || first.size() > source.size() ||
      second.size() != source.size() - first.size()) return false;
  const auto canonical = [](std::vector<int> &ids) {
    std::sort(ids.begin(), ids.end());
    return !ids.empty() && ids.front() > 0 &&
           std::adjacent_find(ids.begin(), ids.end()) == ids.end();
  };
  if (!canonical(source) || !canonical(first) || !canonical(second)) return false;
  /* Check every source corner has exactly one destination, not just
   * those carrying sparse corrections. Equal counts are insufficient. */
  size_t a = 0, b = 0;
  for (const int id : source) {
    const bool in_a = a < first.size() && first[a] == id;
    const bool in_b = b < second.size() && second[b] == id;
    if (in_a == in_b) return false;
    a += in_a;
    b += in_b;
  }
  if (a != first.size() || b != second.size()) return false;
  return true;
}

/* source/first/second may be in arbitrary grid order. resolve_prior must
 * certify source High; unchanged_response must certify exact destination
 * High AND unchanged numerical correction response. A false response
 * identifies a re-solve dependency, not permission to publish that record.
 * The caller must independently verify full geometry and native ownership. */
template<typename Resolve, typename Unchanged>
bool plan_separate_corrections(const CorrectionState &prior,
                              const int uid,
                              const int level,
                              std::vector<int> source,
                              std::vector<int> first,
                              std::vector<int> second,
                              Resolve resolve_prior,
                              Unchanged unchanged_response,
                              SeparateCorrectionPlan &out)
{
  if (uid <= 0 || level < 1 || level > 13 || first.empty() || second.empty() ||
      first.size() > source.size() || second.size() != source.size() - first.size())
    return false;
  const uint32_t side = (uint32_t(1) << (level - 1)) + 1;
  const uint32_t area = side * side;
  try {
    if (!separate_corner_partition_valid(source, first, second)) return false;
    const auto valid_source = [&](const auto &row) {
      return std::binary_search(source.begin(), source.end(), row.corner_id) &&
             resolve_prior(row);
    };
    if ((!prior.axis.empty() && !validate_axis_records(prior.axis, uid, level, area, valid_source)) ||
        (!prior.low.empty() && !validate_records(prior.low, uid, level, area, valid_source)))
      return false;
    SeparateCorrectionPlan candidate;
    const auto route = [&](const auto &rows, auto &out_a, auto &out_b, auto key) {
      for (const auto &row : rows) {
        const bool to_first = std::binary_search(first.begin(), first.end(), row.corner_id);
        auto &destination = to_first ? out_a : out_b;
        auto &rebase = to_first ? candidate.first_rebase : candidate.second_rebase;
        destination.push_back(row);
        if (!unchanged_response(to_first, row)) rebase.push_back(key(row));
      }
    };
    route(prior.axis, candidate.first.axis, candidate.second.axis, axis_key);
    route(prior.low, candidate.first.low, candidate.second.low, record_key);
    const auto unique_keys = [](auto &keys) {
      std::sort(keys.begin(), keys.end());
      keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    };
    unique_keys(candidate.first_rebase);
    unique_keys(candidate.second_rebase);
    out = std::move(candidate);
    return true;
  }
  catch (...) {
    return false;
  }
}

/* A native owning allocation must appear only once across the source
 * and both prepared children. Null sparse/uniform pages are not owners.
 * This only records allocation identity, not contents, lifetime or
 * implicit-sharing metadata; the native adapter must enumerate every
 * admitted writable owning page after validating its descriptor. */
class SeparateOwnedPages {
  std::unordered_set<const void *> addresses_;

 public:
  bool add(const void *address) noexcept
  {
    try {
      return !address || addresses_.insert(address).second;
    }
    catch (...) {
      return false; /* Refuse admission if the census cannot be completed. */
    }
  }

  bool contains(const void *address) const { return addresses_.find(address) != addresses_.end(); }
  size_t size() const { return addresses_.size(); }
};

/* Provenance journal for DETACHED raw allocations. Record only at a proven
 * allocation site, never infer ownership from a descriptor walk. Deleters
 * must release exactly the recorded allocation, not traverse child pointers.
 * Pointer aliases in candidate descriptors do not grant ownership. The caller
 * must disarm descriptors before ledger cleanup and retire/transfer entries
 * at every remap, replacement and ownership handoff. The exact detached
 * companion path uses this journal continuously; native Mesh/BMesh CustomData
 * lifetimes and Main publication are not covered. */
class SeparateAllocationLedger {
 public:
  using Release = void (*)(void *) noexcept;

 private:
  std::unordered_map<void *, Release> entries_;
  /* F5-C01: independently retained ownership tokens, never raw page deleters.
   * Dormant until the regional writer and publication census are integrated. */
  struct SharedReference {
    void *token;
    Release release_token;
  };
  std::unordered_map<const void *, SharedReference> shared_;

 public:
  SeparateAllocationLedger() = default;
  SeparateAllocationLedger(const SeparateAllocationLedger &) = delete;
  SeparateAllocationLedger &operator=(const SeparateAllocationLedger &) = delete;
  ~SeparateAllocationLedger() noexcept { dispose_all(); }

  bool track_fresh(void *address, Release release, const SeparateOwnedPages &protected_pages) noexcept
  {
    try {
      return address && release && !protected_pages.contains(address) && !contains_shared(address) &&
             entries_.emplace(address, release).second;
    }
    catch (...) {
      return false; /* Caller retains its allocation guard on refusal. */
    }
  }

  /* On success the ledger takes one already-acquired token. On refusal the
   * caller retains it. The token must pin the page until released. */
  bool track_shared(const void *page, void *token, Release release_token,
                    const SeparateOwnedPages &protected_pages) noexcept
  {
    if (!page || !token || !release_token || !protected_pages.contains(page) ||
        contains(page)) {
      return false;
    }
    try {
      return shared_.emplace(page, SharedReference{token, release_token}).second;
    }
    catch (...) {
      return false;
    }
  }

  bool contains_shared(const void *page) const { return shared_.find(page) != shared_.end(); }
  size_t shared_size() const noexcept { return shared_.size(); }

  /* Borrow a token only with its exact registered release function as a
   * type/provenance witness. The ledger remains the owner. The caller must
   * serialize access and acquire its own reference before releasing it. */
  const void *borrow_shared_token(const void *page, Release expected_release) const noexcept
  {
    const auto found = shared_.find(page);
    if (!expected_release || found == shared_.end() ||
        found->second.release_token != expected_release) {
      return nullptr;
    }
    return found->second.token;
  }


  bool release_shared(const void *page) noexcept
  {
    const auto found = shared_.find(page);
    if (found == shared_.end()) return false;
    const SharedReference reference = found->second;
    shared_.erase(found);
    reference.release_token(reference.token);
    return true;
  }

  /* Transfer ownership away without freeing. Unknown addresses never free. */
  bool transfer(void *address) noexcept { return entries_.erase(address) == 1; }

  bool dispose(void *address) noexcept
  {
    const auto found = entries_.find(address);
    if (found == entries_.end()) return false;
    const Release release = found->second;
    entries_.erase(found);
    release(address);
    return true;
  }

  void dispose_all() noexcept
  {
    while (!entries_.empty()) {
      dispose(entries_.begin()->first);
    }
    while (!shared_.empty()) {
      release_shared(shared_.begin()->first);
    }
  }

  bool contains(const void *address) const { return entries_.find(const_cast<void *>(address)) != entries_.end(); }

  /* Handoff only after complete detached construction. The descriptor now
   * owns all registered allocations; never use on a partial copy. */
  void release_all_to_owner() noexcept { entries_.clear(); }
  /* Existing private handoff deliberately does not transfer shared tokens.
   * A future managed handoff must explicitly consume them before publication. */

  size_t size() const noexcept { return entries_.size(); }
};

/* Allocation-free, reversible exchange of exactly the DNA companion owner
 * fields. The modifier ID, linked-list position, runtime, subdivision
 * settings, texture/shrinkwrap ID references and padding stay in place.
 * Requires independent fully-owned descriptors, equal top levels and no
 * live readers. Caller must retire/invalidate all dependent native views
 * and synchronize Mesh/BMesh authority. This is NOT a complete Separate
 * transaction; no Main or undo operations occur here. */
template<typename Modifier>
void exchange_separate_companion_payload(Modifier &a, Modifier &b) noexcept
{
  using std::swap;
  swap(a.sculpt_layers.first, b.sculpt_layers.first);
  swap(a.sculpt_layers.last, b.sculpt_layers.last);
  swap(a.sculpt_layer_active, b.sculpt_layer_active);
  swap(a.sculpt_layer_recording, b.sculpt_layer_recording);
  swap(a.sculpt_layer_uid_high_water, b.sculpt_layer_uid_high_water);
  swap(a.sculpt_color_grids, b.sculpt_color_grids);
  swap(a.sculpt_color_grids_num, b.sculpt_color_grids_num);
  swap(a.sculpt_color_level, b.sculpt_color_level);
  swap(a.sculpt_color_attribute, b.sculpt_color_attribute);
  swap(a.sculpt_color_attributes.first, b.sculpt_color_attributes.first);
  swap(a.sculpt_color_attributes.last, b.sculpt_color_attributes.last);
  swap(a.sculpt_face_set_grids, b.sculpt_face_set_grids);
  swap(a.sculpt_face_set_grids_num, b.sculpt_face_set_grids_num);
  swap(a.sculpt_face_set_level, b.sculpt_face_set_level);
  swap(a.sculpt_corner_ids, b.sculpt_corner_ids);
  swap(a.sculpt_corner_ids_num, b.sculpt_corner_ids_num);
}

/* Only for a newly shallow-copied descriptor which does not own any
 * companion allocation. Remove every borrowed owning field without freeing
 * anything. Preserve non-owning settings/ID references. Never call on an
 * already-owned modifier: that would leak its payloads. */
template<typename Modifier>
void forget_borrowed_separate_companions(Modifier &m) noexcept
{
  m.sculpt_layers.first = nullptr;
  m.sculpt_layers.last = nullptr;
  m.sculpt_layer_active = 0;
  m.sculpt_layer_recording = 0;
  m.sculpt_layer_uid_high_water = 0;
  m.sculpt_color_grids = nullptr;
  m.sculpt_color_grids_num = 0;
  m.sculpt_color_level = 0;
  for (char &c : m.sculpt_color_attribute) c = '\0';
  m.sculpt_color_attributes.first = nullptr;
  m.sculpt_color_attributes.last = nullptr;
  m.sculpt_face_set_grids = nullptr;
  m.sculpt_face_set_grids_num = 0;
  m.sculpt_face_set_level = 0;
  m.sculpt_corner_ids = nullptr;
  m.sculpt_corner_ids_num = 0;
}

/* Reversible private two-owner exchange. No callback may throw or allocate
 * in this phase: all admission, readers and topology must be settled first.
 * It deliberately has no Mesh/Main/Depsgraph side effects. Returning false
 * from the final witness restores the original two sets of fields. */
template<typename Modifier, typename Witness>
bool try_exchange_separate_pair(Modifier &live_first,
                                Modifier &live_second,
                                Modifier &private_first,
                                Modifier &private_second,
                                Witness &&witness) noexcept
{
  static_assert(noexcept(witness()));
  if (&live_first == &live_second || &live_first == &private_first ||
      &live_first == &private_second || &live_second == &private_first ||
      &live_second == &private_second || &private_first == &private_second ||
      live_first.totlvl != private_first.totlvl ||
      live_second.totlvl != private_second.totlvl)
    return false;
  exchange_separate_companion_payload(live_first, private_first);
  exchange_separate_companion_payload(live_second, private_second);
  if (!witness()) {
    exchange_separate_companion_payload(live_second, private_second);
    exchange_separate_companion_payload(live_first, private_first);
    return false;
  }
  return true;
}

struct SeparateLayerPlan {
  int uid = 0;
  SeparateCorrectionPlan split;
};

/* Explicit finite set of native carry witnesses. Keep layer ordering and
 * the real current state, then test all muted, each omitted, isolated
 * positive/negative strengths. Repeat with correction lanes removed.
 * This is not a proof over all possible animation curves. */
struct SeparateCarryWitness {
  int isolated = -1;
  int omitted = -1;
  float strength = 0.0f;
  bool plain = false;
};

inline bool separate_carry_witnesses(int layers, std::vector<SeparateCarryWitness> &out)
{
  if (layers < 1 || layers > 4) return false;
  std::vector<SeparateCarryWitness> candidate;
  for (bool plain : {false, true}) {
    candidate.push_back({-1, -1, 0.0f, plain});
    candidate.push_back({-1, layers, 0.0f, plain});
    for (int k = 0; k < layers; k++) {
      candidate.push_back({-1, k, 0.0f, plain});
      candidate.push_back({k, -1, 1.0f, plain});
      candidate.push_back({k, -1, -1.0f, plain});
    }
  }
  out.swap(candidate);
  return true;
}

}  // namespace blender::bke::multires_layer_residual

namespace blender {
struct Mesh;
struct MultiresModifierData;
namespace bke::multires_layers {
/* Read native source records and verify actual High bits. Every retained
 * correction is conservatively marked for numeric response validation.
 * No modifier, Mesh or evaluator publication on success or refusal. */
/* Detached Separate only, after verified source census and exact partition.
 * When final_mesh is supplied, allocate routed companion directories and the
 * binding directly in its corner order. Legacy remap fault probes retain the
 * old-order route; the detached Mesh is discarded on any refusal.
 * With omit_corrections, Axis/Low must be independently reconstructed.
 * Source extents must have been validated by the native source census.
 * Destination must be a disarmed, empty owner. Remap before evaluation.
 * The caller must abandon the pair on failure and disarm BOTH graphs before
 * releasing the common ledger. No recursive clear or ownership handoff. */
bool copy_separate_private_subset(MultiresModifierData &dst,
                                  const MultiresModifierData &src,
                                  const std::vector<int> &selected_ids,
                                  bool omit_corrections,
                                  const multires_layer_residual::SeparateOwnedPages &protected_pages,
                                  multires_layer_residual::SeparateAllocationLedger &ledger,
                                  Mesh *final_mesh = nullptr);

/* Bounded native qualification only: clone the complete old modifier into a
 * disarmed descriptor under a separate ledger, for replacement/rollback tests.
 * Caller must certify source ownership and retain the ledger through restoration. */
bool copy_separate_private_full(MultiresModifierData &dst,
                                const MultiresModifierData &src,
                                const multires_layer_residual::SeparateOwnedPages &protected_pages,
                                multires_layer_residual::SeparateAllocationLedger &ledger);

/* Validate both private companion graphs against one construction journal.
 * No traversal of unregistered nodes/directories; cleanup uses the journal,
 * never the graph. Native Mesh/BMesh ownership is a separate contract. */
bool separate_modifier_pair_provenance_valid(
    const MultiresModifierData &first,
    const MultiresModifierData &second,
    const multires_layer_residual::SeparateAllocationLedger &ledger);

bool separate_correction_storage_plan(
    const MultiresModifierData &source,
    const Mesh &mesh,
    const std::vector<int> &first,
    const std::vector<int> &second,
    std::vector<multires_layer_residual::SeparateLayerPlan> &out);

/* Diagnostic single effective Low-only layer, same-quad coupled records, already
 * rebased detached child. Installs proposed Low only on that private child;
 * a false result requires discarding the child, never publishing it.
 * Verify full and muted native reconstruction against source corner IDs. */
/* Verify independent HR non-geometric storage by stable corner identity.
 * No comparison of padding in descriptors and no live owner mutation. */
/* Read-only native ownership census of source and both detached children.
 * Never grants publication authority or accepts borrowed writable pages. */
bool separate_source_ownership_valid(const Mesh &mesh,
                                     const MultiresModifierData &mmd,
                                     multires_layer_residual::SeparateOwnedPages *additional = nullptr);

/* A joint census of all three owners, not an authorization to free a
 * candidate that fails the check. */
bool separate_pair_ownership_valid(const Mesh &source_mesh,
                                   const MultiresModifierData &source,
                                   const Mesh &first_mesh,
                                   const MultiresModifierData &first,
                                   const Mesh &second_mesh,
                                   const MultiresModifierData &second);

bool separate_channel_subset_matches(const Mesh &source_mesh,
                                     const MultiresModifierData &source,
                                     const Mesh &child_mesh,
                                     const MultiresModifierData &child);

/* Conservative Axis/Low carry on an already rebased detached child.
 * Both correction kinds retain their own storage and exact High witness.
 * Verify full, muted, omitted and isolated signed-strength native views.
 * Failure requires discarding the child. No publication authorization. */
bool separate_corrected_carry_probe(
    const Mesh &source_mesh,
    const MultiresModifierData &source,
    const Mesh &child_mesh,
    MultiresModifierData &child,
    const std::vector<multires_layer_residual::SeparateLayerPlan> &plans,
    bool first,
    multires_layer_residual::SeparateAllocationLedger &ledger);

bool separate_corrected_low_probe(
    const Mesh &source_mesh,
    const MultiresModifierData &source,
    const Mesh &child_mesh,
    MultiresModifierData &child,
    const multires_layer_residual::CorrectionState &prior,
    multires_layer_residual::SeparateAllocationLedger &ledger);
}
}

