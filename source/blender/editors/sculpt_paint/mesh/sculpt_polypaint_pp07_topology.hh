/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace blender::ed::sculpt_paint::color {
/* Stroke-owned, bounded direct-mapped cache. Only immutable topology belongs
 * here. Never store colors, hidden state, masks, factors or weights.
 * Collisions replace entries; large fans use the original query. */
template<class List> class PP07TopologyCache {
 public:
  struct Entry {
    List duplicates;
    List neighbors;
  };
 private:
  struct Slot {
    int index=-1;
    Entry entry;
  };
  static constexpr size_t capacity=8192;
  static constexpr size_t max_fan=64;
  std::vector<Slot> slots_;
  const void *identity_=nullptr;
  int side_=0,grids_=0;
  uint64_t hits_=0,misses_=0;
 public:
  uint64_t hits() const { return hits_; }
  uint64_t misses() const { return misses_; }
  void bind(const void *identity,int side,int grids) {
    if(identity!=identity_||side!=side_||grids!=grids_){
      slots_.clear();
      identity_=identity;side_=side;grids_=grids;
    }
  }
 private:
  template<class Loader> const Entry &lookup(int index,Loader &load,Entry &fallback) {
    if(index<0){fallback=load(index);return fallback;}
    if(slots_.empty())slots_.resize(capacity);
    uint32_t hash=uint32_t(index);
    hash^=hash>>16;hash*=0x7feb352du;hash^=hash>>15;
    auto &slot=slots_[hash&(capacity-1)];
    if(slot.index==index){++hits_;return slot.entry;}
    ++misses_;
    fallback=load(index);
    if(size_t(fallback.duplicates.size())<=max_fan&&size_t(fallback.neighbors.size())<=max_fan){
      slot.entry=std::move(fallback);slot.index=index;return slot.entry;
    }
    return fallback;
  }
 public:
  template<class Loader> Entry get(int index,Loader load) {
    Entry fallback;
    return lookup(index,load,fallback);
  }
  /* Copy only the requested list. Never return references that could be
   * invalidated by a later colliding cache lookup in the caller. */
  template<class Loader> List get_duplicates(int index,Loader load) {
    Entry fallback;
    return lookup(index,load,fallback).duplicates;
  }
  template<class Loader> List get_neighbors(int index,Loader load) {
    Entry fallback;
    return lookup(index,load,fallback).neighbors;
  }
};
}
