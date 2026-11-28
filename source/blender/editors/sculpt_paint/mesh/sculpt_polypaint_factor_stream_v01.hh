/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <vector>
#include <utility>
namespace blender::ed::sculpt_paint::color {
struct PP01FactorStream : std::vector<std::pair<int,float>> {
 const_iterator find(int index) const {
  const auto it=std::lower_bound(begin(),end(),index,[](const auto &entry,int key){return entry.first<key;});
  return it!=end()&&it->first==index?it:end();
 }
 void finalize(){
  const auto less=[](const auto &a,const auto &b){return a.first<b.first;};
  if(!std::is_sorted(begin(),end(),less))std::stable_sort(begin(),end(),less);
  erase(std::unique(begin(),end(),[](const auto &a,const auto &b){return a.first==b.first;}),end());
 }
};
}
