// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME03-D1: exact read-only master channel addressing and bounded page
 * cursor. A backend MUST hold immutable source identity for the whole call.
 * No native storage replacement, writer or persistence authority. */
#include "vme_raw_query.hh"
#include <cstring>
#include <memory>

namespace vme {
enum class MasterKind {displacement,layer,mask};
struct MasterChannel {
  MasterKind kind;
  U64 layer_id;
  unsigned words() const {return kind==MasterKind::mask?1:3;}
  bool valid()const{
    return (kind==MasterKind::layer && layer_id!=0) ||
           ((kind==MasterKind::displacement || kind==MasterKind::mask) && layer_id==0);
  }
  bool operator==(const MasterChannel &other)const{
    return kind==other.kind && layer_id==other.layer_id;
  }
};
struct MasterPage {
  Binding binding;
  MasterChannel channel;
  U64 first_word,count;
};
enum class PageRead {complete,explicit_zero,missing,error};
// A backend returns complete only if it supplied every requested word.
// explicit_zero is an authoritative sparse-page record, never inferred
// from missing storage, read failure or absence of resident data.
// Words are host uint32_t holding original IEEE binary32 bits.
struct MasterStats {U64 loads=0,hits=0,words_read=0;};
template<class Backend,class Cancel>
class MasterReader {
  const Layout &layout_;
  const Binding expected_;
  Backend &backend_;
  Cancel cancel_;
  std::unique_ptr<std::uint32_t[]> pages_;
  // Fixed payload slots, with an MRU permutation (no counter wrap).
  // Metadata is separately bounded by slot count; no per-read allocation.
  std::vector<std::optional<MasterPage>> slots_;
  std::vector<std::size_t> order_;
  U64 page_words_,max_loads_,max_words_,payload_bytes_=0;
  MasterStats stats_;
  void invalidate(){for(auto &slot:slots_)slot.reset();}
  void promote(std::size_t position){
    std::rotate(order_.begin(),order_.begin()+position,order_.begin()+position+1);
  }
  Status live()const{
    if(cancel_())return Status::cancelled;
    return backend_.binding()==expected_?Status::ok:Status::stale;
  }
  Status word(MasterChannel channel,U64 offset,U64 total,std::uint32_t &out){
    if(auto s=live();s!=Status::ok){invalidate();return s;}
    U64 first=offset-offset%page_words_;
    U64 count=std::min(page_words_,total-first);
    for(std::size_t pos=0;pos<order_.size();++pos){
      auto slot=order_[pos];
      const auto &cached=slots_[slot];
      if(cached && cached->channel==channel && cached->first_word==first && cached->count==count){
        ++stats_.hits;
        out=pages_[slot*std::size_t(page_words_)+std::size_t(offset-first)];
        promote(pos);
        return Status::ok;
      }
    }
    if(stats_.loads>=max_loads_ || count>max_words_-stats_.words_read)return Status::budget;
    // Prefer empty slots, otherwise evict least recently used. A failed
    // fill never publishes its staging bytes or invalidates other slots.
    std::size_t pos=order_.size()-1;
    for(std::size_t i=order_.size();i>0;--i){
      if(!slots_[order_[i-1]]){pos=i-1;break;}
    }
    auto slot=order_[pos];
    slots_[slot].reset();
    auto *page=pages_.get()+slot*std::size_t(page_words_);
    MasterPage request{expected_,channel,first,count};
    ++stats_.loads;stats_.words_read+=count;
    auto result=backend_.read(request,page);
    if(auto s=live();s!=Status::ok){invalidate();return s;}
    if(result==PageRead::explicit_zero){
      if(channel.kind!=MasterKind::layer)return Status::invalid;
      std::fill_n(page,std::size_t(count),std::uint32_t(0));
    }else if(result!=PageRead::complete)return Status::evaluator_refused;
    slots_[slot]=request;
    promote(pos);
    out=page[std::size_t(offset-first)];
    return Status::ok;
  }
 public:
  // Page budget in bytes is checked BEFORE allocating. Reader is single
  // consumer; multiple cursors must be separately admitted by their caller.
  MasterReader(const Layout &layout,Binding expected,Backend &backend,Cancel cancel,
               U64 page_words,U64 byte_budget,U64 max_loads,U64 max_words,
               U64 page_slots=1)
      :layout_(layout),expected_(expected),backend_(backend),cancel_(std::move(cancel)),
       page_words_(page_words),max_loads_(max_loads),max_words_(max_words)
  {
    U64 words;
    if(!expected.valid() || expected.level!=layout.level() || !page_words ||
       !page_slots || page_slots>256 ||
       !mul(page_words,page_slots,words) ||
       !mul(words,sizeof(std::uint32_t),payload_bytes_) || payload_bytes_>byte_budget ||
       words>std::numeric_limits<std::size_t>::max()/sizeof(std::uint32_t))throw Status::budget;
    pages_.reset(new std::uint32_t[std::size_t(words)]);
    slots_.resize(std::size_t(page_slots));
    order_.resize(std::size_t(page_slots));
    for(std::size_t i=0;i<order_.size();++i)order_[i]=i;
  }
  MasterReader(const MasterReader &)=delete;
  MasterReader &operator=(const MasterReader &)=delete;
  MasterStats stats()const{return stats_;}
  U64 resident_bytes()const{return payload_bytes_;}
  U64 slots()const{return slots_.size();}
  Binding binding()const{return backend_.binding();}
  // No output change on partial read, cancellation, stale binding or budget.
  Status read_words(MasterChannel channel,Sample sample,std::array<std::uint32_t,3> &out){
    auto index=layout_.index(sample);
    U64 total,first;
    if(!channel.valid() || !index || !mul(layout_.count(),channel.words(),total) ||
       !mul(*index,channel.words(),first))return Status::invalid;
    std::array<std::uint32_t,3> staged{};
    try{
      for(unsigned i=0;i<channel.words();++i)
        if(auto s=word(channel,first+i,total,staged[i]);s!=Status::ok)return s;
      if(auto s=live();s!=Status::ok){invalidate();return s;}
      out=staged;
      return Status::ok;
    }catch(const std::bad_alloc &){invalidate();return Status::allocation_failed;}
     catch(const std::length_error &){invalidate();return Status::allocation_failed;}
  }
  // Geometry consumers can choose stricter numeric admission without
  // changing stored bits; read_words is the exact persistence-level API.
  Status read_finite(MasterChannel channel,Sample sample,std::array<float,3> &out){
    std::array<std::uint32_t,3> words{};
    if(auto s=read_words(channel,sample,words);s!=Status::ok)return s;
    std::array<float,3> values{};
    for(unsigned i=0;i<channel.words();++i){
      std::memcpy(&values[i],&words[i],sizeof(float));
      if(!std::isfinite(values[i]))return Status::nonfinite;
    }
    if(channel.kind==MasterKind::mask && (values[0]<0 || values[0]>1))return Status::invalid;
    out=values;
    return Status::ok;
  }
};
} // namespace vme
