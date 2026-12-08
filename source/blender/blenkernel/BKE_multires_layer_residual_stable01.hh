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

}  // namespace blender::bke::multires_layer_residual
