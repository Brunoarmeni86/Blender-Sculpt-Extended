/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <unordered_map>

namespace blender::bke::multires_layers::resident_high {

/* Temporary index for a single detached immutable snapshot preparation.
 * The caller retains every registered page token until the index dies.
 * It never owns a master address, and hash equality is not content equality.
 * Byte comparison preserves signed zero, NaN payloads, and all float bits. */
class HighSnapshotInternIndex {
  struct Entry {
    const void *data;
    size_t bytes;
    size_t page;
  };
  std::unordered_multimap<uint64_t, Entry> entries_;

 public:
  static uint64_t fingerprint(const void *data, const size_t bytes)
  {
    const auto *p = static_cast<const unsigned char *>(data);
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < bytes; ++i) {
      hash = (hash ^ p[i]) * UINT64_C(1099511628211);
    }
    return hash;
  }

  std::optional<size_t> find(const uint64_t hash, const void *data, const size_t bytes) const
  {
    if (!data || !bytes) {
      return std::nullopt;
    }
    const auto range = entries_.equal_range(hash);
    for (auto it = range.first; it != range.second; ++it) {
      const auto &entry = it->second;
      if (entry.bytes == bytes && std::memcmp(data, entry.data, bytes) == 0) {
        return entry.page;
      }
    }
    return std::nullopt;
  }

  void remember(const uint64_t hash, const void *data, const size_t bytes, const size_t page)
  {
    if (data && bytes) {
      entries_.emplace(hash, Entry{data, bytes, page});
    }
  }
};

}  // namespace blender::bke::multires_layers::resident_high
