/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace stable01_smooth {
/* Value-owned graph: no Mesh, PBVH, session or stroke pointers survive a call.
 * The ordered edge sequence is the exact key, including orientation, duplicates
 * and self edges. Retain the historical CSR insertion order. */
struct CsrCache {
  using Edge = std::array<int,2>;
  int vertices = 0;
  std::vector<Edge> edges;
  std::vector<int> offsets, neighbors;

  static uint64_t payload_bytes(int n, size_t e)
  {
    return (uint64_t(n)+1)*sizeof(int)+uint64_t(e)*(sizeof(Edge)+2*sizeof(int));
  }

  template<class Getter,class Observer>
  bool prepare(int n, size_t count, Getter get, Observer observe, bool &hit)
  {
    hit=false;
    if (n<=0 || n>=std::numeric_limits<int>::max() ||
        count>size_t(std::numeric_limits<int>::max()/2)) return false;
    bool same=vertices==n && edges.size()==count;
    size_t nonself=0;
    for (size_t i=0;i<count;++i) {
      const Edge e=get(i);
      if (e[0]<0 || e[1]<0 || e[0]>=n || e[1]>=n) return false;
      if (same && edges[i]!=e) same=false;
      if (e[0]!=e[1]) { ++nonself; observe(e); }
    }
    if (!nonself) return false;
    if (same) {hit=true; return true;}
    /* Construct off to the side. A failed allocation leaves the old graph
     * intact. All indices were validated above; caller holds mesh read scope. */
    CsrCache next;
    next.vertices=n;
    next.edges.resize(count);
    next.offsets.resize(size_t(n)+1,0);
    for (size_t i=0;i<count;++i) {
      const Edge e=get(i);
      next.edges[i]=e;
      if (e[0]==e[1]) continue;
      ++next.offsets[e[0]+1]; ++next.offsets[e[1]+1];
    }
    for (int i=1;i<=n;++i) next.offsets[i]+=next.offsets[i-1];
    next.neighbors.resize(next.offsets.back());
    std::vector<int> cursor=next.offsets;
    for (const Edge &e:next.edges) {
      if (e[0]==e[1]) continue;
      next.neighbors[cursor[e[0]]++]=e[1];
      next.neighbors[cursor[e[1]]++]=e[0];
    }
    *this=std::move(next);
    return true;
  }
};
}
