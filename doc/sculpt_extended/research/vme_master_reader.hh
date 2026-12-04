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
  std::unique_ptr<std::uint32_t[]> page_;
  U64 page_words_,max_loads_,max_words_;
  MasterStats stats_;
  std::optional<MasterPage> cached_;
  Status live()const{
    if(cancel_())return Status::cancelled;
    return backend_.binding()==expected_?Status::ok:Status::stale;
  }
  Status word(MasterChannel channel,U64 offset,U64 total,std::uint32_t &out){
    if(auto s=live();s!=Status::ok){cached_.reset();return s;}
    U64 first=offset-offset%page_words_;
    U64 count=std::min(page_words_,total-first);
    if(cached_ && cached_->channel==channel && cached_->first_word==first &&
       cached_->count==count){
      ++stats_.hits;
    }else{
      cached_.reset(); // no stale/partially overwritten page can be observed
      if(stats_.loads>=max_loads_ || count>max_words_-stats_.words_read)return Status::budget;
      MasterPage request{expected_,channel,first,count};
      ++stats_.loads;stats_.words_read+=count;
      auto result=backend_.read(request,page_.get());
      if(auto s=live();s!=Status::ok)return s;
      if(result==PageRead::explicit_zero){
        if(channel.kind!=MasterKind::layer)return Status::invalid;
        std::fill_n(page_.get(),std::size_t(count),std::uint32_t(0));
      }else if(result!=PageRead::complete)return Status::evaluator_refused;
      cached_=request;
    }
    out=page_[std::size_t(offset-first)];
    return Status::ok;
  }
 public:
  // Page budget in bytes is checked BEFORE allocating. Reader is single
  // consumer; multiple cursors must be separately admitted by their caller.
  MasterReader(const Layout &layout,Binding expected,Backend &backend,Cancel cancel,
               U64 page_words,U64 byte_budget,U64 max_loads,U64 max_words)
      :layout_(layout),expected_(expected),backend_(backend),cancel_(std::move(cancel)),
       page_words_(page_words),max_loads_(max_loads),max_words_(max_words)
  {
    U64 bytes;
    if(!expected.valid() || expected.level!=layout.level() || !page_words ||
       !mul(page_words,sizeof(std::uint32_t),bytes) || bytes>byte_budget ||
       page_words>std::numeric_limits<std::size_t>::max()/sizeof(std::uint32_t))throw Status::budget;
    page_.reset(new std::uint32_t[std::size_t(page_words)]);
  }
  MasterReader(const MasterReader &)=delete;
  MasterReader &operator=(const MasterReader &)=delete;
  MasterStats stats()const{return stats_;}
  U64 resident_bytes()const{return page_words_*sizeof(std::uint32_t);}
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
      if(auto s=live();s!=Status::ok){cached_.reset();return s;}
      out=staged;
      return Status::ok;
    }catch(const std::bad_alloc &){cached_.reset();return Status::allocation_failed;}
     catch(const std::length_error &){cached_.reset();return Status::allocation_failed;}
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
