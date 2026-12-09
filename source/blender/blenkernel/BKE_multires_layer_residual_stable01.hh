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

inline bool same_axis_record(const AxisRecord &a, const AxisRecord &b)
{
  return a.layer_uid == b.layer_uid && a.level == b.level &&
         axis_key(a) == axis_key(b) && a.expected_high == b.expected_high &&
         a.tangent_z == b.tangent_z;
}

template<typename R> struct CorrectionEdit {
  std::optional<R> expected, proposed;
};

using ResidualEdit = CorrectionEdit<Record>;
using AxisEdit = CorrectionEdit<AxisRecord>;

inline ResidualKey edit_key(const ResidualEdit &edit)
{
  return record_key(edit.expected ? *edit.expected : *edit.proposed);
}

/* No implicit deletion, resampling, or rebinding. Every affected old key
 * requires an explicit edit (including intentional exact retention).
 * All retained high bits must still resolve after the proposed High changes.
 * Inputs and output remain unchanged on refusal; output is exchanged only
 * after all checks. This is preparation, not publication or a live lease. */
template<typename R, typename Before, typename After, typename Key, typename Same, typename Validate>
bool reconcile_domain(const std::vector<R> &prior,
                       const std::vector<ResidualKey> &affected,
                       const std::vector<CorrectionEdit<R>> &edits,
                       int uid, int level, uint32_t area,
                       Before resolve_before, After resolve_after,
                       std::vector<R> &out, Key key_of, Same same, Validate validate)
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
    const auto key_of_edit = [&](const CorrectionEdit<R> &edit) {
      return key_of(edit.expected ? *edit.expected : *edit.proposed);
    };
    if (!prior.empty() && !validate(prior, uid, level, area, resolve_before))
      return false;
    for (size_t j = 0; j < edits.size(); ++j) {
      const auto &edit = edits[j];
      if ((!edit.expected && !edit.proposed) ||
          (edit.expected && edit.proposed &&
           key_of(*edit.expected) != key_of(*edit.proposed))) return false;
      const auto key = key_of_edit(edit);
      if ((j && !(key_of_edit(edits[j - 1]) < key)) ||
          !std::binary_search(affected.begin(), affected.end(), key)) return false;
    }
    for (const auto &record : prior) {
      const auto key = key_of(record);
      if (!std::binary_search(affected.begin(), affected.end(), key)) continue;
      const auto found = std::lower_bound(edits.begin(), edits.end(), key,
          [&](const CorrectionEdit<R> &edit, const ResidualKey &k) { return key_of_edit(edit) < k; });
      if (found == edits.end() || key_of_edit(*found) != key) return false;
    }
    std::vector<R> candidate(prior);
    for (const auto &edit : edits) {
      const auto key = key_of_edit(edit);
      const auto found = std::lower_bound(candidate.begin(), candidate.end(), key,
          [&](const R &r, const ResidualKey &k) { return key_of(r) < k; });
      const bool present = found != candidate.end() && key_of(*found) == key;
      if (present != bool(edit.expected) ||
          (present && !same(*found, *edit.expected))) return false;
      if (edit.proposed) {
        if (present) *found = *edit.proposed;
        else candidate.insert(found, *edit.proposed);
      }
      else {
        candidate.erase(found);
      }
    }
    if (candidate.size() > 128 ||
        (!candidate.empty() && !validate(candidate, uid, level, area, resolve_after)))
      return false;
    out.swap(candidate);
    return true;
  }
  catch (...) {
    return false;
  }
}

template<typename Before, typename After>
bool reconcile_records(const std::vector<Record> &prior,
                       const std::vector<ResidualKey> &affected,
                       const std::vector<ResidualEdit> &edits,
                       int uid, int level, uint32_t area,
                       Before before, After after, std::vector<Record> &out)
{
  return reconcile_domain(prior, affected, edits, uid, level, area, before, after, out,
      record_key, same_record,
      [](const auto &rows, int u, int l, uint32_t a, auto resolve) {
        return validate_records(rows, u, l, a, resolve);
      });
}

template<typename Before, typename After>
bool reconcile_axis_records(const std::vector<AxisRecord> &prior,
                            const std::vector<ResidualKey> &affected,
                            const std::vector<AxisEdit> &edits,
                            int uid, int level, uint32_t area,
                            Before before, After after, std::vector<AxisRecord> &out)
{
  return reconcile_domain(prior, affected, edits, uid, level, area, before, after, out,
      axis_key, same_axis_record,
      [](const auto &rows, int u, int l, uint32_t a, auto resolve) {
        return validate_axis_records(rows, u, l, a, resolve);
      });
}

/* Q08C1: paired candidate construction. No output publication unless both
 * domains are independently complete against the same before/after High
 * witness. The caller still owns native page preparation and full geometry
 * admission; these records do not authorize a commit. */
struct CorrectionState {
  std::vector<AxisRecord> axis;
  std::vector<Record> low;
};

template<typename Before, typename After>
bool reconcile_corrections(const CorrectionState &prior,
                           const std::vector<ResidualKey> &affected,
                           const std::vector<AxisEdit> &axis_edits,
                           const std::vector<ResidualEdit> &low_edits,
                           int uid, int level, uint32_t area,
                           Before before, After after, CorrectionState &out)
{
  CorrectionState candidate;
  if (!reconcile_axis_records(prior.axis, affected, axis_edits, uid, level, area,
                              before, after, candidate.axis) ||
      !reconcile_records(prior.low, affected, low_edits, uid, level, area,
                         before, after, candidate.low)) return false;
  out.axis.swap(candidate.axis);
  out.low.swap(candidate.low);
  return true;
}

}  // namespace blender::bke::multires_layer_residual
