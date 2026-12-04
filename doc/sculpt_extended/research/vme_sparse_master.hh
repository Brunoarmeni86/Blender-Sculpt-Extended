// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME03-D3: bounded read-only sparse extent index over a caller-pinned
 * immutable stream. No native persistence format or write authority.
 * Holes are missing, not implicit zero. Only explicit layer zero extents
 * can supply +0 words; no quantization or geometric approximation. */
#include "vme_master_reader.hh"
#include <istream>
#include <tuple>

namespace vme {
enum class ExtentKind {stored,zero};
struct MasterExtent {
  MasterChannel channel;
  U64 first_word,count,byte_offset;
  ExtentKind kind;
};
inline auto channel_order(MasterChannel c){return std::make_tuple(c.kind,c.layer_id);}
inline auto extent_order(const MasterExtent &e){return std::make_tuple(channel_order(e.channel),e.first_word);}
class SparseMasterStream {
  std::istream &input_;
  Binding binding_;
  std::vector<MasterExtent> extents_;
  U64 size_=0;
  static bool supported(U64 v){return v<=U64(std::numeric_limits<std::streamoff>::max());}
  bool read_stored(const MasterExtent &e,U64 first,U64 count,std::uint32_t *dst){
    U64 relative,offset,bytes,end;
    if(!mul(first-e.first_word,4,relative) || !add(e.byte_offset,relative,offset) ||
       !mul(count,4,bytes) || !add(offset,bytes,end) || end>size_ ||
       !supported(offset) || bytes>U64(std::numeric_limits<std::streamsize>::max()) ||
       bytes>std::numeric_limits<std::size_t>::max())return false;
    input_.clear();
    input_.seekg(static_cast<std::streamoff>(offset),std::ios::beg);
    if(!input_)return false;
    auto *raw=reinterpret_cast<unsigned char *>(dst);
    input_.read(reinterpret_cast<char *>(raw),static_cast<std::streamsize>(bytes));
    if(!input_ || input_.gcount()!=static_cast<std::streamsize>(bytes))return false;
    for(U64 i=0;i<count;++i){
      auto *q=raw+std::size_t(i*4);
      dst[std::size_t(i)]=std::uint32_t(q[0])|(std::uint32_t(q[1])<<8)|
                          (std::uint32_t(q[2])<<16)|(std::uint32_t(q[3])<<24);
    }
    return true;
  }
 public:
  SparseMasterStream(std::istream &input,const Layout &layout,Binding binding,
                     std::vector<MasterExtent> extents,U64 max_extents,U64 metadata_budget)
      :input_(input),binding_(binding),extents_(std::move(extents))
  {
    U64 metadata,validation_bytes;
    if(!binding.valid() || binding.level!=layout.level() ||
       extents_.empty() || extents_.size()>max_extents ||
       !mul(extents_.capacity(),sizeof(MasterExtent),metadata) ||
       !mul(extents_.size(),sizeof(std::pair<U64,U64>),validation_bytes) ||
       !add(metadata,validation_bytes,metadata) || metadata>metadata_budget)throw Status::budget;
    input_.clear();input_.seekg(0,std::ios::end);
    auto end=input_.tellg();
    if(!input_ || end<std::streampos(0))throw Status::evaluator_refused;
    size_=U64(static_cast<std::streamoff>(end));
    std::sort(extents_.begin(),extents_.end(),[](const auto &a,const auto &b){
      return extent_order(a)<extent_order(b);
    });
    std::vector<std::pair<U64,U64>> physical;
    physical.reserve(extents_.size());
    for(std::size_t i=0;i<extents_.size();++i){
      const auto &e=extents_[i];
      U64 total,last;
      if(!e.channel.valid() || !e.count || !mul(layout.count(),e.channel.words(),total) ||
         !add(e.first_word,e.count,last) || last>total)throw Status::invalid;
      if(i && extents_[i-1].channel==e.channel &&
         extents_[i-1].first_word+extents_[i-1].count>e.first_word)throw Status::invalid;
      if(e.kind==ExtentKind::zero){
        if(e.channel.kind!=MasterKind::layer || e.byte_offset)throw Status::invalid;
      }else if(e.kind==ExtentKind::stored){
        U64 bytes,end_byte;
        if(e.byte_offset%4 || !mul(e.count,4,bytes) ||
           !add(e.byte_offset,bytes,end_byte) || end_byte>size_ || !supported(end_byte))
          throw Status::invalid;
        physical.emplace_back(e.byte_offset,end_byte);
      }else throw Status::invalid;
    }
    std::sort(physical.begin(),physical.end());
    for(std::size_t i=1;i<physical.size();++i)
      if(physical[i-1].second>physical[i].first)throw Status::invalid;
  }
  Binding binding()const{return binding_;}
  U64 extents()const{return extents_.size();}
  PageRead read(const MasterPage &p,std::uint32_t *dst){
    U64 end;
    if(!(p.binding==binding_) || !p.channel.valid() || !p.count || !dst ||
       p.count>std::numeric_limits<std::size_t>::max()/sizeof(std::uint32_t) ||
       !add(p.first_word,p.count,end))return PageRead::error;
    auto key=std::make_tuple(channel_order(p.channel),p.first_word);
    auto it=std::upper_bound(extents_.begin(),extents_.end(),key,
      [](const auto &k,const MasterExtent &e){return k<extent_order(e);});
    if(it!=extents_.begin())--it;
    // Preflight logical coverage before writing caller staging. Any hole is
    // missing, even if other pieces are known zero.
    U64 at=p.first_word;
    auto scan=it;
    for(;at<end;++scan){
      if(scan==extents_.end() || !(scan->channel==p.channel) ||
         at<scan->first_word || at>=scan->first_word+scan->count)return PageRead::missing;
      at=std::min(end,scan->first_word+scan->count);
    }
    bool only_zero=true;
    at=p.first_word;
    try{
      for(;at<end;++it){
        U64 count=std::min(end,it->first_word+it->count)-at;
        auto *out=dst+std::size_t(at-p.first_word);
        if(it->kind==ExtentKind::zero)std::fill_n(out,std::size_t(count),std::uint32_t(0));
        else{
          only_zero=false;
          if(!read_stored(*it,at,count,out))return PageRead::error;
        }
        at+=count;
      }
    }catch(const std::ios_base::failure &){return PageRead::error;}
    return only_zero?PageRead::explicit_zero:PageRead::complete;
  }
};
} // namespace vme
