// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VME03-D2: testable dense-channel backing stream adapter.
 * External manifest and immutable stream are caller-owned. This is NOT a
 * .blend format, native sidecar format, transactional store or sparse codec.
 * Single consumer; a separate stream is required per concurrent cursor. */
#include "vme_master_reader.hh"
#include <istream>

namespace vme {
struct MasterRange {MasterChannel channel; U64 byte_offset,word_count;};
class MasterStream {
  std::istream &input_;
  Binding binding_;
  std::vector<MasterRange> ranges_;
  U64 size_;
  static bool supported(U64 value){
    return value<=U64(std::numeric_limits<std::streamoff>::max());
  }
 public:
  MasterStream(std::istream &input,const Layout &layout,Binding binding,
               std::vector<MasterRange> ranges,U64 max_ranges)
      :input_(input),binding_(binding),ranges_(std::move(ranges)),size_(0)
  {
    if(!binding.valid() || binding.level!=layout.level() ||
       ranges_.empty() || ranges_.size()>max_ranges)throw Status::invalid;
    input_.clear();
    input_.seekg(0,std::ios::end);
    auto end=input_.tellg();
    if(!input_ || end<std::streampos(0))throw Status::evaluator_refused;
    size_=U64(static_cast<std::streamoff>(end));
    std::sort(ranges_.begin(),ranges_.end(),[](const auto &a,const auto &b){
      return a.byte_offset<b.byte_offset;
    });
    U64 previous_end=0;
    for(std::size_t i=0;i<ranges_.size();++i){
      const auto &r=ranges_[i];
      U64 expected,bytes,last;
      if(!r.channel.valid() || r.byte_offset%4 ||
         !mul(layout.count(),r.channel.words(),expected) || expected!=r.word_count ||
         !mul(r.word_count,4,bytes) || !add(r.byte_offset,bytes,last) ||
         r.byte_offset<previous_end || last>size_ || !supported(last))
        throw Status::invalid;
      for(std::size_t j=0;j<i;++j)
        if(ranges_[j].channel==r.channel)throw Status::invalid;
      previous_end=last;
    }
  }
  Binding binding()const{return binding_;}
  PageRead read(const MasterPage &p,std::uint32_t *dst){
    if(!(p.binding==binding_) || !p.channel.valid() || !p.count || !dst)
      return PageRead::error;
    auto it=std::find_if(ranges_.begin(),ranges_.end(),[&](const auto &r){
      return r.channel==p.channel;
    });
    if(it==ranges_.end())return PageRead::missing;
    U64 relative,offset,bytes,end;
    if(p.first_word>=it->word_count || p.count>it->word_count-p.first_word ||
       !mul(p.first_word,4,relative) || !add(it->byte_offset,relative,offset) ||
       !mul(p.count,4,bytes) || !add(offset,bytes,end) ||
       end>size_ || !supported(offset) ||
       bytes>U64(std::numeric_limits<std::streamsize>::max()) ||
       bytes>std::numeric_limits<std::size_t>::max())return PageRead::error;
    try{
      input_.clear();
      input_.seekg(static_cast<std::streamoff>(offset),std::ios::beg);
      if(!input_)return PageRead::error;
      // Use caller's already admitted page as staging. Decode each little
      // endian word in place; no additional full-page allocation.
      auto *raw=reinterpret_cast<unsigned char *>(dst);
      input_.read(reinterpret_cast<char *>(raw),static_cast<std::streamsize>(bytes));
      if(!input_ || input_.gcount()!=static_cast<std::streamsize>(bytes))return PageRead::error;
      for(U64 i=0;i<p.count;++i){
        auto *q=raw+std::size_t(i*4);
        std::uint32_t value=std::uint32_t(q[0])|(std::uint32_t(q[1])<<8)|
                            (std::uint32_t(q[2])<<16)|(std::uint32_t(q[3])<<24);
        dst[std::size_t(i)]=value;
      }
      return PageRead::complete;
    }catch(const std::ios_base::failure &){return PageRead::error;}
  }
};
} // namespace vme
