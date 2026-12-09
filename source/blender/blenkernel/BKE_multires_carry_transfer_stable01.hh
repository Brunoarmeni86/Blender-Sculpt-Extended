/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_layer_residual_stable01.hh"

namespace blender::bke::multires_layer_residual::carry_transfer {

/* Diagnostic transfer between two isolated file-load processes. Not DNA,
 * not a runtime ticket and never publication authority. All float values
 * are IEEE binary32 bits. Empty old High denotes an implicit page.
 * The outer native adapter must independently bind the exact source file,
 * cage, other layers, masks, visibility and the reconstructed target.
 * A packet alone cannot certify those conditions. */
struct Page {
  int corner = 0;
  std::vector<Bits> old_high, next_high;
};
struct Packet {
  int modifier_uid = 0, layer_uid = 0, level = 0;
  uint32_t strength_bits = 0;
  std::vector<int> corners; /* Ordered complete corner identity. */
  std::vector<Page> pages; /* Strictly ordered by corner ID. */
  CorrectionState before, after;
  std::vector<Bits> target; /* Canonical CCG positions, not raw PTEX. */
};

constexpr size_t byte_limit = 32u * 1024u * 1024u;
constexpr size_t sample_limit = 131072;
constexpr size_t word_limit = byte_limit / sizeof(uint32_t);
constexpr uint32_t magic = 0x52434334u;
constexpr uint32_t version = 1u;

inline bool valid(const Packet &p)
{
  if (p.modifier_uid <= 0 || p.layer_uid <= 0 || p.level < 2 || p.level > 9 ||
      (p.strength_bits & 0x7f800000u) == 0x7f800000u ||
      (p.strength_bits & 0x7fffffffu) < 0x358637bdu ||
      p.corners.empty() || p.corners.size() > sample_limit ||
      p.pages.empty() || p.pages.size() > 128)
    return false;
  const uint32_t side = (1u << (p.level-1)) + 1;
  const uint32_t area = side*side;
  if (p.corners.size() > sample_limit/area || p.target.size()!=p.corners.size()*area)
    return false;
  auto sorted = p.corners;
  std::sort(sorted.begin(),sorted.end());
  if (sorted.front()<=0 || std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end())
    return false;
  const auto contains = [&](int id) {
    return std::binary_search(sorted.begin(),sorted.end(),id);
  };
  const auto finite_page = [](const auto &values) {
    return std::all_of(values.begin(),values.end(),[](Bits b){ return finite(b); });
  };
  int previous=0;
  for (const auto &page:p.pages) {
    if (page.corner<=previous || !contains(page.corner) ||
        (!page.old_high.empty() && page.old_high.size()!=area) ||
        page.next_high.size()!=area ||
        !finite_page(page.old_high) || !finite_page(page.next_high))
      return false;
    previous=page.corner;
  }
  if (!finite_page(p.target)) return false;
  /* Retained keys outside changed pages need an independent native High
   * lookup at import; here only their structural validity is checked. */
  const auto state_ok = [&](const CorrectionState &state,bool next) {
    const auto resolve = [&](const auto &r) {
      if (!contains(r.corner_id)) return false;
      const auto it=std::lower_bound(p.pages.begin(),p.pages.end(),r.corner_id,
                                    [](const Page &v,int id){return v.corner<id;});
      if (it==p.pages.end() || it->corner!=r.corner_id) return true;
      const auto &high=next ? it->next_high : it->old_high;
      return !high.empty() && r.expected_high==high[r.sample];
    };
    return (state.axis.empty() || validate_axis_records(state.axis,p.layer_uid,p.level,area,resolve)) &&
           (state.low.empty() || validate_records(state.low,p.layer_uid,p.level,area,resolve));
  };
  return state_ok(p.before,false) && state_ok(p.after,true);
}

/* Explicit word order; no struct padding, pointers, size_t or host float
 * serialization. The file adapter must encode each word little-endian. */
inline bool encode(const Packet &p,std::vector<uint32_t> &out)
{
  try {
    if (!valid(p)) return false;
    std::vector<uint32_t> w;
    const auto word=[&](uint32_t x){ if (w.size()>=word_limit) return false; w.push_back(x); return true; };
    const auto bits=[&](Bits b){return word(b[0]) && word(b[1]) && word(b[2]);};
    const auto values=[&](const std::vector<Bits> &v){
      if (!word(uint32_t(v.size()))) return false;
      for (Bits b:v) if (!bits(b)) return false;
      return true;
    };
    const auto state=[&](const CorrectionState &s){
      if (!word(uint32_t(s.axis.size())) || !word(uint32_t(s.low.size()))) return false;
      for (const auto &r:s.axis)
        if (!word(uint32_t(r.corner_id)) || !word(r.sample) || !bits(r.expected_high) ||
            !word(r.tangent_z)) return false;
      for (const auto &r:s.low)
        if (!word(uint32_t(r.corner_id)) || !word(r.sample) || !bits(r.expected_high) ||
            !bits(r.low)) return false;
      return true;
    };
    if (!word(magic) || !word(version) || !word(uint32_t(p.modifier_uid)) ||
        !word(uint32_t(p.layer_uid)) || !word(uint32_t(p.level)) || !word(p.strength_bits) ||
        !word(uint32_t(p.corners.size())) || !word(uint32_t(p.pages.size()))) return false;
    for (int id:p.corners) if (!word(uint32_t(id))) return false;
    for (const auto &page:p.pages)
      if (!word(uint32_t(page.corner)) || !values(page.old_high) || !values(page.next_high)) return false;
    if (!state(p.before) || !state(p.after) || !values(p.target)) return false;
    out.swap(w);
    return true;
  }
  catch (...) { return false; }
}

/* Decode all extents before allocating; never modify the caller's packet
 * on truncation, malformed identity, nonfinite data or trailing words. */
inline bool decode(const std::vector<uint32_t> &w,Packet &out)
{
  try {
    if (w.size()<8 || w.size()>word_limit) return false;
    size_t cursor=0;
    const auto word=[&](uint32_t &x){if (cursor>=w.size()) return false; x=w[cursor++]; return true;};
    const auto id=[&](int &x){
      uint32_t n=0;
      if (!word(n) || !n || n>uint32_t(std::numeric_limits<int>::max())) return false;
      x=int(n); return true;
    };
    const auto bits=[&](Bits &b){return word(b[0]) && word(b[1]) && word(b[2]);};
    const auto values=[&](std::vector<Bits> &v,size_t limit){
      uint32_t n=0;
      if (!word(n) || n>limit || n>(w.size()-cursor)/3) return false;
      v.resize(n);
      for (auto &b:v) if (!bits(b)) return false;
      return true;
    };
    Packet p;
    uint32_t tag=0,ver=0,ncorners=0,npages=0;
    if (!word(tag) || tag!=magic || !word(ver) || ver!=version ||
        !id(p.modifier_uid) || !id(p.layer_uid) || !id(p.level) ||
        p.level<2 || p.level>9 || !word(p.strength_bits) ||
        !word(ncorners) || !word(npages) || !ncorners || !npages || npages>128 ||
        ncorners>w.size()-cursor) return false;
    const size_t side=(size_t(1)<<(p.level-1))+1,area=side*side;
    if (ncorners>sample_limit/area || npages>ncorners) return false;
    p.corners.resize(ncorners);
    for (auto &corner:p.corners) if (!id(corner)) return false;
    p.pages.resize(npages);
    for (auto &page:p.pages)
      if (!id(page.corner) || !values(page.old_high,area) || !values(page.next_high,area)) return false;
    const auto state=[&](CorrectionState &s){
      uint32_t na=0,nl=0;
      if (!word(na) || !word(nl) || na>128 || nl>128 ||
          size_t(na)*6+size_t(nl)*8>w.size()-cursor) return false;
      s.axis.resize(na); s.low.resize(nl);
      for (auto &r:s.axis) {
        r.layer_uid=p.layer_uid; r.level=p.level;
        if (!id(r.corner_id) || !word(r.sample) || !bits(r.expected_high) || !word(r.tangent_z))
          return false;
      }
      for (auto &r:s.low) {
        r.layer_uid=p.layer_uid; r.level=p.level;
        if (!id(r.corner_id) || !word(r.sample) || !bits(r.expected_high) || !bits(r.low))
          return false;
      }
      return true;
    };
    if (!state(p.before) || !state(p.after) || !values(p.target,size_t(ncorners)*area) ||
        cursor!=w.size() || !valid(p)) return false;
    out=std::move(p);
    return true;
  }
  catch (...) { return false; }
}

}  // namespace blender::bke::multires_layer_residual::carry_transfer
