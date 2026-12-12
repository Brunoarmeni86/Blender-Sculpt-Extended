/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace blender::draw::pbvh::compact_normal_halo {

/* Sparse inverse membership for the one-ring of cross-leaf vertices.
 * No dense vertex->node array. Bounds are logical entries, not an RSS claim.
 * Build is transactional: no partial index may authorize a regional refresh. */
class Index {
 public:
  using Member = std::pair<int, int>; /* vertex, leaf */
 private:
  std::vector<Member> members_;
  bool ready_ = false;

  template<class T> static bool append_bounded(std::vector<T> &out, T value, size_t limit)
  {
    if (out.size() >= limit) return false;
    if (out.size() == out.capacity()) {
      const size_t growth = out.capacity() > limit / 2 ? limit :
          std::min(limit, std::max(size_t(16), out.capacity() * 2));
      out.reserve(growth);
    }
    out.push_back(value);
    return true;
  }
  static void unique_sorted(std::vector<int> &items)
  {
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
  }
 public:
  static constexpr size_t vertex_limit = 262144;
  static constexpr size_t member_limit = 524288;
  static constexpr size_t query_limit = 262144;
  bool ready() const { return ready_; }
  size_t size() const { return members_.size(); }
  void clear()
  {
    std::vector<Member>().swap(members_);
    ready_ = false;
  }

  /* enumerate_shared(emit), enumerate_ring(vertex,emit), enumerate_members(emit)
   * return false on incomplete enumeration. Emitters return false at budget
   * overflow; the builder must stop or refuse. All IDs are validated by caller. */
  template<class Shared, class Ring, class Members>
  bool build(Shared enumerate_shared, Ring enumerate_ring, Members enumerate_members,
             size_t vertices = vertex_limit, size_t memberships = member_limit)
  {
    clear();
    std::vector<int> shared, halo;
    bool ok = true;
    auto push_vertex = [&](std::vector<int> &dst, int vertex) {
      if (!ok || vertex < 0 || !append_bounded(dst, vertex, vertices)) {
        ok = false;
        return false;
      }
      return true;
    };
    if (!enumerate_shared([&](int v) { return push_vertex(shared, v); }) || !ok) return false;
    unique_sorted(shared);
    for (const int v : shared) {
      if (!push_vertex(halo, v) ||
          !enumerate_ring(v, [&](int w) { return push_vertex(halo, w); }) || !ok)
        return false;
    }
    unique_sorted(halo);
    std::vector<Member> result;
    if (!halo.empty() &&
        !enumerate_members([&](int v, int node) {
          if (!ok || v < 0 || node < 0) { ok = false; return false; }
          if (!std::binary_search(halo.begin(), halo.end(), v)) return true;
          if (!append_bounded(result, Member{v,node}, memberships)) {
            ok = false;
            return false;
          }
          return true;
        })) return false;
    if (!ok) return false;
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    /* Every halo vertex must have at least one consumer and each shared
     * vertex at least two; otherwise do not authorize any regional update. */
    for (const int v : halo) {
      auto it = std::lower_bound(result.begin(), result.end(), Member{v,0});
      if (it == result.end() || it->first != v) return false;
      if (std::binary_search(shared.begin(), shared.end(), v)) {
        ++it;
        if (it == result.end() || it->first != v) return false;
      }
    }
    members_.swap(result);
    ready_ = true;
    return true;
  }

  template<class Emit> bool visit(int vertex, bool required, Emit emit) const
  {
    if (!ready_ || vertex < 0) return false;
    auto it = std::lower_bound(members_.begin(), members_.end(), Member{vertex,0});
    if (it == members_.end() || it->first != vertex) return !required;
    for (; it != members_.end() && it->first == vertex; ++it) {
      if (!emit(it->second)) return false;
    }
    return true;
  }
};

}  // namespace blender::draw::pbvh::compact_normal_halo
