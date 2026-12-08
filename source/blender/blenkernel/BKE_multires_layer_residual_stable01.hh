/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <tuple>
#include <string_view>
#include <vector>
#include <optional>
#include <utility>

namespace blender::bke::multires_layer_residual {

/* IDs are local to the logical modifier/file history, not globally unique.
 * Owner/view lifetime remains independently required, especially across
 * memfile undo and file copies. Zero means legacy/unassigned. */
struct IdentityAudit {
  bool valid = false;
  int maximum = 0;
  size_t unassigned = 0;
};

inline IdentityAudit inspect_ids(std::vector<int> ids, int high_water)
{
  if (high_water < 0) return {};
  IdentityAudit audit{true, high_water, 0};
  std::sort(ids.begin(), ids.end());
  int previous = 0;
  for (int id : ids) {
    if (id < 0 || (id && id == previous)) return {};
    if (!id) ++audit.unassigned;
    audit.maximum = std::max(audit.maximum, id);
    previous = id;
  }
  return audit;
}

inline int next_id(const IdentityAudit &audit)
{
  return audit.valid && audit.maximum < std::numeric_limits<int>::max() ?
             audit.maximum + 1 : 0;
}

/* Assigned IDs never fall back to names. Legacy matching requires both
 * sides unassigned and a unique match in the already resolved modifier. */
inline bool identity_matches(int saved_uid, std::string_view saved_name,
                             int live_uid, std::string_view live_name)
{
  if (saved_uid < 0 || live_uid < 0) return false;
  return saved_uid > 0 ? saved_uid == live_uid :
                        live_uid == 0 && saved_name == live_name;
}

using Bits = std::array<uint32_t, 3>;

/* Proposed sparse file record contract; NOT yet a serialized DNA array.
 * No pointer, PTEX coordinate, absolute position, or runtime grid index.
 * Expected high bits certify the original payload during admission, not
 * a universal validity rule for future authorized sculpt edits. */
struct Record {
  int layer_uid = 0, corner_id = 0, level = 0;
  uint32_t sample = 0;
  Bits expected_high{}, low{};
};

inline bool key_less(const Record &a, const Record &b)
{
  return std::tie(a.corner_id, a.sample) < std::tie(b.corner_id, b.sample);
}

inline bool finite(Bits b)
{
  for (auto v : b) if ((v & 0x7f800000u) == 0x7f800000u) return false;
  return true;
}

/* The caller must independently verify actual owner, topology and level.
 * No projection across levels; no duplicate keys or implicit rebinding.
 * The callback resolves corner identity and validates the high payload.
 * Failure leaves caller-owned staging unpublished. */
template<typename Resolve>
bool validate_records(const std::vector<Record> &records,
                      int uid, int level, uint32_t area, Resolve resolve)
{
  if (uid <= 0 || level < 1 || level > 13 || records.empty() || records.size() > 128)
    return false;
  const uint32_t side = (uint32_t(1) << (level - 1)) + 1;
  if (area != side * side) return false;
  for (size_t i = 0; i < records.size(); ++i) {
    const Record &r = records[i];
    if (r.layer_uid != uid || r.corner_id <= 0 || r.level != level || r.sample >= area ||
        !finite(r.expected_high) || !finite(r.low) ||
        ((r.low[0] | r.low[1] | r.low[2]) & 0x7fffffffu) == 0 ||
        (i && !key_less(records[i - 1], r)) || !resolve(r)) return false;
  }
  return true;
}

/* Q07F3a: private carry reconciliation. Affected keys are the caller's
 * conservative residual-relevant writer set, NOT a final surface closure.
 * The native owner must separately validate scope, eligibility, topology,
 * and the complete reconstructed surface before any transaction. */
using ResidualKey = std::pair<int, uint32_t>;

inline ResidualKey record_key(const Record &r)
{
  return {r.corner_id, r.sample};
}

inline bool same_record(const Record &a, const Record &b)
{
  return a.layer_uid == b.layer_uid && a.level == b.level &&
         record_key(a) == record_key(b) && a.expected_high == b.expected_high && a.low == b.low;
}

/* Q07F2b: Axis is a distinct float32 addition AFTER native layer
 * composition; Low is a separate double-accumulated final response.
 * Never reinterpret Axis as Low or fold it into High without an oracle.
 * Pointer-free identity contract only; no SDNA serialization yet. */
struct AxisRecord {
  int layer_uid = 0, corner_id = 0, level = 0;
  uint32_t sample = 0;
  Bits expected_high{};
  uint32_t tangent_z = 0;
};

inline ResidualKey axis_key(const AxisRecord &r)
{
  return {r.corner_id, r.sample};
}

/* The existing native Axis lane is single-owner and interior-only. */
template<typename Resolve>
bool validate_axis_records(const std::vector<AxisRecord> &records,
                           int uid, int level, uint32_t area, Resolve resolve)
{
  if (uid <= 0 || level < 1 || level > 13 || records.empty() || records.size() > 128)
    return false;
  const uint32_t side = (uint32_t(1) << (level - 1)) + 1;
  if (area != side * side) return false;
  for (size_t j = 0; j < records.size(); ++j) {
    const auto &r = records[j];
    if (r.layer_uid != uid || r.corner_id <= 0 || r.level != level ||
        r.sample >= area || r.sample % side == 0 || r.sample % side == side - 1 ||
        r.sample / side == 0 || r.sample / side == side - 1 ||
        !finite(r.expected_high) ||
        (r.tangent_z & 0x7f800000u) == 0x7f800000u ||
        (r.tangent_z & 0x7fffffffu) == 0 ||
        (j && !(axis_key(records[j - 1]) < axis_key(r))) || !resolve(r)) return false;
  }
  return true;
}

struct ResidualEdit {
  std::optional<Record> expected, proposed;
};

inline ResidualKey edit_key(const ResidualEdit &edit)
{
  return record_key(edit.expected ? *edit.expected : *edit.proposed);
}

/* No implicit deletion, resampling, or rebinding. Every affected old key
 * requires an explicit edit (including intentional exact retention).
 * All retained high bits must still resolve after the proposed High changes.
 * Inputs and output remain unchanged on refusal; output is exchanged only
 * after all checks. This is preparation, not publication or a live lease. */
template<typename Before, typename After>
bool reconcile_records(const std::vector<Record> &prior,
                       const std::vector<ResidualKey> &affected,
                       const std::vector<ResidualEdit> &edits,
                       int uid, int level, uint32_t area,
                       Before resolve_before, After resolve_after,
                       std::vector<Record> &out)
{
  if (uid <= 0 || level < 1 || level > 13 || prior.size() > 128 || edits.size() > 128)
    return false;
  const uint32_t side = (uint32_t(1) << (level - 1)) + 1;
  if (area != side * side || !std::is_sorted(affected.begin(), affected.end()) ||
      std::adjacent_find(affected.begin(), affected.end()) != affected.end()) return false;
  for (const auto &key : affected) {
    if (key.first <= 0 || key.second >= area) return false;
  }
  try {
    if (!prior.empty() && !validate_records(prior, uid, level, area, resolve_before))
      return false;
    for (size_t j = 0; j < edits.size(); ++j) {
      const auto &edit = edits[j];
      if ((!edit.expected && !edit.proposed) ||
          (edit.expected && edit.proposed &&
           record_key(*edit.expected) != record_key(*edit.proposed))) return false;
      const auto key = edit_key(edit);
      if ((j && !(edit_key(edits[j - 1]) < key)) ||
          !std::binary_search(affected.begin(), affected.end(), key)) return false;
    }
    for (const auto &record : prior) {
      const auto key = record_key(record);
      if (!std::binary_search(affected.begin(), affected.end(), key)) continue;
      const auto found = std::lower_bound(edits.begin(), edits.end(), key,
          [](const ResidualEdit &edit, const ResidualKey &k) { return edit_key(edit) < k; });
      if (found == edits.end() || edit_key(*found) != key) return false;
    }
    std::vector<Record> candidate(prior);
    for (const auto &edit : edits) {
      const auto key = edit_key(edit);
      const auto found = std::lower_bound(candidate.begin(), candidate.end(), key,
          [](const Record &r, const ResidualKey &k) { return record_key(r) < k; });
      const bool present = found != candidate.end() && record_key(*found) == key;
      if (present != bool(edit.expected) ||
          (present && !same_record(*found, *edit.expected))) return false;
      if (edit.proposed) {
        if (present) *found = *edit.proposed;
        else candidate.insert(found, *edit.proposed);
      }
      else {
        candidate.erase(found);
      }
    }
    if (candidate.size() > 128 ||
        (!candidate.empty() && !validate_records(candidate, uid, level, area, resolve_after)))
      return false;
    out.swap(candidate);
    return true;
  }
  catch (...) {
    return false;
  }
}

}  // namespace blender::bke::multires_layer_residual
