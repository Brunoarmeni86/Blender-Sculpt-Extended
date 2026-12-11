/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cstddef>
#include <map>
#include <vector>
#include <utility>

namespace stable01_smooth {
/* Call-local equivalence classes. Accept only reciprocal, identical groups.
 * The smallest raw ID is the stable representative within this call.
 * No object pointers or high-resolution reverse index survive the dab. */
class CanonicalAliases {
  int total_;
  size_t cap_;
  std::map<int,int> representative_;
  std::map<int,std::vector<int>> groups_;
  bool normalize(int id,std::vector<int> &ids) const
  {
    std::sort(ids.begin(),ids.end());
    return !ids.empty() && ids.front()>=0 && ids.back()<total_ &&
           std::binary_search(ids.begin(),ids.end(),id) &&
           std::adjacent_find(ids.begin(),ids.end())==ids.end() &&
           ids.size()<=cap_;
  }
 public:
  CanonicalAliases(int total,size_t cap):total_(total),cap_(cap) {}
  template<class Getter>
  bool resolve(int id,Getter get,int &canonical)
  {
    if (id<0 || id>=total_) return false;
    const auto found=representative_.find(id);
    if (found!=representative_.end()) {canonical=found->second;return true;}
    std::vector<int> ids;
    if (!get(id,ids) || !normalize(id,ids) ||
        ids.size()>cap_-representative_.size()) return false;
    for (int v:ids) {
      if (representative_.find(v)!=representative_.end()) return false;
      if (v==id) continue;
      std::vector<int> other;
      if (!get(v,other) || !normalize(v,other) || other!=ids) return false;
    }
    canonical=ids.front();
    for (int v:ids) representative_.emplace(v,canonical);
    groups_.emplace(canonical,std::move(ids));
    return true;
  }
  const std::vector<int> &members(int canonical) const
  {
    return groups_.at(canonical);
  }
  size_t raw_count() const {return representative_.size();}
};
}
