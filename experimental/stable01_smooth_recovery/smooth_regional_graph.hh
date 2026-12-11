/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstddef>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace stable01_smooth {
/* The whole one/two-ring support must lie strictly inside a grid. This
 * conservative first live route never treats duplicate seam samples as
 * independent writable vertices or as a physical second-ring identity. */
inline bool interior_support(int x,int y,int side,int rings)
{
  return side>0 && (rings==1 || rings==2) &&
         x>rings && y>rings && x<side-1-rings && y<side-1-rings;
}

/* Raw sample IDs, not seam-equivalence classes. This structure certifies
 * the numerical read footprint only. It does NOT authorize a CCG write. */
struct RegionalGraph {
  std::vector<int> global, active, offsets, neighbors;
  size_t queried_rows=0;
};

/* The historical kernels read one or two rings of each active point.
 * Only active points change between passes; the outer collar is read-only.
 * Preserve neighbor order and multiplicity, including repeated far paths.
 * Rows of outermost collar points may be empty: the kernel never reads them.
 * Getter must return ordered physical neighbor IDs, without alias duplicates.
 * All output remains empty on failure. */
template<class Getter>
bool build_regional_graph(const std::vector<int> &active,
                          int total,int rings,size_t max_points,size_t max_edges,
                          Getter get,RegionalGraph &out)
{
  out=RegionalGraph{};
  if (total<=0 || (rings!=1 && rings!=2) || active.empty() ||
      max_points>size_t(std::numeric_limits<int>::max()-1) ||
      max_edges>size_t(std::numeric_limits<int>::max()) ||
      active.size()>max_points || !std::is_sorted(active.begin(),active.end()) ||
      std::adjacent_find(active.begin(),active.end())!=active.end() ||
      active.front()<0 || active.back()>=total) return false;
  struct Row {int depth; int local=-1; std::vector<int> ids;};
  std::map<int,Row> rows;
  std::vector<int> queue;
  for (int id:active) { rows.emplace(id,Row{0,-1,{}}); queue.push_back(id); }
  size_t edges=0, queried=0;
  for (size_t i=0;i<queue.size();++i) {
    auto &row=rows.find(queue[i])->second;
    if (row.depth>=rings) continue;
    if (!get(queue[i],row.ids) || row.ids.size()>max_edges-edges) return false;
    ++queried;
    edges+=row.ids.size();
    for (int v:row.ids) {
      if (v<0 || v>=total) return false;
      if (rows.find(v)==rows.end()) {
        if (rows.size()>=max_points) return false;
        rows.emplace(v,Row{row.depth+1,-1,{}});
        queue.push_back(v);
      }
    }
  }
  RegionalGraph next;
  next.global.reserve(rows.size()); next.offsets.reserve(rows.size()+1);
  next.neighbors.reserve(edges); next.active.reserve(active.size());
  for (auto &entry:rows) {
    entry.second.local=int(next.global.size());
    next.global.push_back(entry.first);
  }
  for (const auto &entry:rows) {
    next.offsets.push_back(int(next.neighbors.size()));
    for (int v:entry.second.ids) next.neighbors.push_back(rows.find(v)->second.local);
  }
  next.offsets.push_back(int(next.neighbors.size()));
  for (int v:active) next.active.push_back(rows.find(v)->second.local);
  next.queried_rows=queried;
  out=std::move(next);
  return true;
}
}
