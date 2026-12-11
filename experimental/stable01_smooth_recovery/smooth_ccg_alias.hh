/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_subdiv_ccg.hh"
#include "smooth_canonical_aliases.hh"

namespace blender::ed::sculpt_paint::stable01_ccg {
/* Native duplicate lookup, not a publication authority. */
inline bool alias_ids(const SubdivCCG &ccg,const CCGKey &key,int id,std::vector<int> &out)
{
  out.clear();
  if (id<0 || id>=ccg.positions.size()) return false;
  const auto coord=SubdivCCGCoord::from_index(key,id);
  if (!BKE_subdiv_ccg_check_coord_valid(ccg,coord)) return false;
  out.push_back(id);
  if (coord.x>0 && coord.y>0 && coord.x<key.grid_size-1 &&
      coord.y<key.grid_size-1) return true;
  SubdivCCGNeighbors n{};
  BKE_subdiv_ccg_neighbor_coords_get(ccg,coord,true,n);
  for (const auto other:n.duplicates()) {
    if (!BKE_subdiv_ccg_check_coord_valid(ccg,other)) return false;
    out.push_back(other.to_index(key));
  }
  return true;
}
inline bool physical_row(const SubdivCCG &ccg,const CCGKey &key,
                         stable01_smooth::CanonicalAliases &aliases,int canonical,
                         std::vector<int> &row)
{
  const auto get=[&](int id,std::vector<int> &v){return alias_ids(ccg,key,id,v);};
  const auto read=[&](int id,std::vector<int> &out) {
    SubdivCCGNeighbors n{};
    BKE_subdiv_ccg_neighbor_coords_get(ccg,SubdivCCGCoord::from_index(key,id),false,n);
    for (const auto other:n.coords) {
      if (!BKE_subdiv_ccg_check_coord_valid(ccg,other)) return false;
      int v;
      if (!aliases.resolve(other.to_index(key),get,v) || v==canonical) return false;
      out.push_back(v);
    }
    return true;
  };
  if (!read(canonical,row)) return false;
  auto sorted=row;
  std::sort(sorted.begin(),sorted.end());
  if (std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end()) return false;
  for (int id:aliases.members(canonical)) {
    if (id==canonical) continue;
    std::vector<int> other;
    if (!read(id,other)) return false;
    std::sort(other.begin(),other.end());
    if (other!=sorted) return false;
  }
  return true;
}
}
