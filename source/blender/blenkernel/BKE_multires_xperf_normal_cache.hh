/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_xperf_normal_band.hh"
#include "BKE_multires_xperf_normal_tile.hh"
#include <algorithm>
#include <memory>
#include <new>

namespace blender::bke::xperf {

/* F19-B1/N3C: serialized derived tile cache. This is not a native lease,
 * persistent master, or proof that a normal producer is reconstructible.
 * Caller must prove scope and complete per-grid source revision including
 * halo, producer and pending seam state. Unknown writes retire this instance.
 * No borrowed payload escapes, no dynamic allocation after bind. */
struct NormalCacheScope {
  uint64_t owner = 0, view = 0, layout = 0, producer = 0, epoch = 0;
  bool valid() const { return owner && view && layout && producer && epoch; }
  bool operator==(const NormalCacheScope &b) const
  {
    return owner == b.owner && view == b.view && layout == b.layout &&
           producer == b.producer && epoch == b.epoch;
  }
};

struct NormalTileKey {
  uint64_t grid = 0, revision = 0;
  int x = 0, y = 0;
  bool operator==(const NormalTileKey &b) const
  {
    return grid == b.grid && revision == b.revision && x == b.x && y == b.y;
  }
};

using NormalTileBits = std::array<NormalBits, normal_tile_side * normal_tile_side>;

class NormalTileCache {
  struct Entry {
    NormalTileKey key{};
    NormalTileBits data{};
    bool ready = false;
  };
  NormalCacheScope scope_{};
  uint64_t grids_ = 0, slots_ = 0, bytes_ = 0;
  int side_ = 0;
  bool bound_ = false, retired_ = false;
  std::unique_ptr<uint64_t[]> revisions_;
  std::unique_ptr<Entry[]> entries_;

  bool matches(NormalCacheScope s) const { return bound_ && !retired_ && s == scope_; }
  bool shape(NormalTileKey k, int &w, int &h) const
  {
    if (k.grid >= grids_ || !k.revision || k.revision != revisions_[k.grid] ||
        k.x < 2 || k.y < 2 || k.x >= side_ - 2 || k.y >= side_ - 2 ||
        (k.x - 2) % normal_tile_side || (k.y - 2) % normal_tile_side)
    {
      return false;
    }
    w = std::min(normal_tile_side, side_ - 2 - k.x);
    h = std::min(normal_tile_side, side_ - 2 - k.y);
    return true;
  }
  uint64_t slot(NormalTileKey k) const
  {
    /* Unsigned hash wrap is intentional; collisions are misses/evictions. */
    return ((k.grid * UINT64_C(11400714819323198485)) ^
            (uint64_t(k.x) * UINT64_C(14029467366897019727)) ^
            (uint64_t(k.y) * UINT64_C(1609587929392839161))) % slots_;
  }

 public:
  NormalTileCache() = default;
  NormalTileCache(const NormalTileCache &) = delete;
  NormalTileCache &operator=(const NormalTileCache &) = delete;
  bool bind(NormalCacheScope s, uint64_t grids, int side, uint64_t slots,
            uint64_t budget, int inject_fail = 0)
  {
    if (bound_ || retired_ || !s.valid() || !grids || !slots || side < 5 ||
        grids > budget / sizeof(uint64_t) ||
        grids > std::numeric_limits<std::size_t>::max() / sizeof(uint64_t))
      return false;
    const uint64_t rev_bytes = grids * sizeof(uint64_t);
    if (slots > (budget - rev_bytes) / sizeof(Entry) ||
        slots > std::numeric_limits<std::size_t>::max() / sizeof(Entry))
      return false;
    std::unique_ptr<uint64_t[]> revisions(inject_fail == 1 ? nullptr :
                                           new (std::nothrow) uint64_t[std::size_t(grids)]{});
    if (!revisions) return false;
    std::unique_ptr<Entry[]> entries(inject_fail == 2 ? nullptr :
                                     new (std::nothrow) Entry[std::size_t(slots)]);
    if (!entries) return false;
    revisions_ = std::move(revisions);
    entries_ = std::move(entries);
    scope_ = s;
    grids_ = grids;
    slots_ = slots;
    side_ = side;
    bytes_ = rev_bytes + slots * sizeof(Entry);
    bound_ = true;
    return true;
  }

  uint64_t bytes() const { return bytes_; }
  /* O(1) invalidation. An older asynchronous result cannot repopulate
   * the invalidated grid. Revisions never wrap or move backwards. */
  bool advance(NormalCacheScope s, uint64_t grid, uint64_t revision)
  {
    if (!matches(s) || grid >= grids_ || !revision || revision <= revisions_[grid])
      return false;
    revisions_[grid] = revision;
    return true;
  }

  bool put(NormalCacheScope s, NormalTileKey k, int w, int h, const NormalTileBits &data)
  {
    int ew = 0, eh = 0;
    if (!matches(s) || !shape(k, ew, eh) || w != ew || h != eh) return false;
    Entry &e = entries_[slot(k)];
    /* A tile at the same revision is immutable. A differing second
     * producer result must not silently overwrite valid evidence. */
    if (e.ready && e.key == k) return e.data == data;
    e.key = k;
    e.data = data;
    e.ready = true;
    return true;
  }

  bool get(NormalCacheScope s, NormalTileKey k, int &w, int &h, NormalTileBits &out) const
  {
    int ew = 0, eh = 0;
    if (!matches(s) || !shape(k, ew, eh)) return false;
    const Entry &e = entries_[slot(k)];
    if (!e.ready || !(e.key == k)) return false;
    out = e.data;
    w = ew;
    h = eh;
    return true;
  }

  /* Unknown source changes destroy all cache evidence, including revision
   * metadata. Never rebind a retired instance. Callers must establish a
   * fresh independent epoch and quiescent lifetime for a new instance. */
  void retire()
  {
    retired_ = true;
    entries_.reset();
    revisions_.reset();
    bytes_ = 0;
  }
};

}  // namespace blender::bke::xperf
