/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_multichannel_recovery_stage.hh"
#include "BKE_multires_categorical_recovery_image.hh"
#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <vector>

namespace blender::bke::multires_journal {

/* Detached immutable page store. This is not a native DNA allocator,
 * disk format or authority for uninstrumented native writers.
 * Missing key means unknown/not captured, NOT implicit zero. */
enum class PageEncoding : uint8_t { Absent, Uniform, Dense };
struct PageImage {
  PageEncoding encoding=PageEncoding::Absent;
  uint64_t samples=0;
  int level=0;
  int32_t scalar=0;
  std::vector<unsigned char> bytes;
  bool valid(RecoveryDomain domain) const {
    if (!samples || samples>16785409 || level<0 || level>13) return false;
    size_t stride=0;
    switch(domain) {
      case RecoveryDomain::Displacement:
      case RecoveryDomain::SculptLayer: stride=12; break;
      case RecoveryDomain::Color: stride=16; break;
      case RecoveryDomain::Mask:
      case RecoveryDomain::BaseMask:
      case RecoveryDomain::FaceSet: stride=4; break;
      case RecoveryDomain::Visibility: break;
      default: return false;
    }
    if (encoding==PageEncoding::Absent)
      return bytes.empty() && (domain==RecoveryDomain::Visibility?(scalar==0 || scalar==1):scalar==0);
    if (encoding==PageEncoding::Uniform)
      return domain==RecoveryDomain::FaceSet && bytes.empty();
    if (encoding!=PageEncoding::Dense ||
        (domain==RecoveryDomain::Visibility && scalar!=0 && scalar!=1)) return false;
    const uint64_t expected=stride?samples*stride:((samples+31)/32)*4;
    return expected<=64*1024*1024 && bytes.size()==expected;
  }
  bool exact(const PageImage &b) const {
    return encoding==b.encoding && samples==b.samples && level==b.level &&
           scalar==b.scalar && bytes==b.bytes;
  }
};
/* Lossless detached adapter for the existing point categorical format.
 * Preserve implicit coarse visibility, uniform Face Set metadata and
 * exact materialized words (including padding). Unsupported storage
 * versions and non-lattice page shapes are refused. No native allocator. */
inline bool categorical_to_page(const CategoricalRecoveryImage &image,PageImage &out)
{
  if (!image.valid() || image.bytes.size()>size_t(64)*1024*1024) return false;
  try {
  PageImage next;
  next.encoding=image.encoding==RecoveryEncoding::Implicit?PageEncoding::Absent:
      image.encoding==RecoveryEncoding::Uniform?PageEncoding::Uniform:PageEncoding::Dense;
  next.samples=image.sites();
  next.level=image.level;
  next.scalar=image.scalar;
  next.bytes=image.bytes;
  if (!next.valid(image.domain)) return false;
  out=std::move(next);
  return true;
  }
  catch(const std::bad_alloc &) { return false; }
}
inline bool page_to_categorical(const PageImage &page,RecoveryDomain domain,
                                CategoricalRecoveryImage &out)
{
  if (!page.valid(domain) || page.level<1 ||
      (domain!=RecoveryDomain::FaceSet && domain!=RecoveryDomain::Visibility)) return false;
  const uint64_t side=(uint64_t(1)<<(page.level-1))+1;
  if (page.samples!=side*side ||
      (domain==RecoveryDomain::FaceSet && page.encoding==PageEncoding::Absent)) return false;
  try {
  CategoricalRecoveryImage image;
  image.domain=domain;
  image.encoding=page.encoding==PageEncoding::Absent?RecoveryEncoding::Implicit:
      page.encoding==PageEncoding::Uniform?RecoveryEncoding::Uniform:RecoveryEncoding::Materialized;
  image.level=page.level;
  image.storage_version=0;
  image.scalar=page.scalar;
  image.bytes=page.bytes;
  if (!image.valid() || image.sites()!=page.samples) return false;
  out=std::move(image);
  return true;
  }
  catch(const std::bad_alloc &) { return false; }
}

struct ImmutablePageEdit {
  RecoveryPageKey key;
  const PageImage *candidate=nullptr;
  const PageImage *independent=nullptr;
};
enum class PagePublishResult { Published, Unchanged, Stale, Invalid, Budget, Allocation };

/* Persistent AVL directory: a write copies only the search path and
 * rotations, while untouched nodes and immutable page arrays are shared.
 * Input pages are COPIED into sealed allocations, not moved from a caller
 * that may still possess a writable pointer. Each published Head is new.
 * CAS provides coherent readers and atomic multi-page publication. */
class ImmutablePageStore {
  using Page=std::shared_ptr<const PageImage>;
  struct Node;
  using Tree=std::shared_ptr<const Node>;
  struct Node {
    RecoveryPageKey key;
    Page image;
    Tree left,right;
    int height;
    Node(RecoveryPageKey k,Page p,Tree l,Tree r,int h)
        :key(k),image(std::move(p)),left(std::move(l)),right(std::move(r)),height(h) {}
  };
  struct Identity {};
  struct Head {
    std::shared_ptr<const Identity> identity;
    RecoveryScope scope;
    uint64_t revision;
    Tree root;
  };
  using HeadPtr=std::shared_ptr<const Head>;
  HeadPtr head_;
  struct BudgetExceeded {};
  struct Work {
    size_t remaining, nodes=0, bytes=0;
    void charge(size_t n) {
      if(n>remaining) throw BudgetExceeded{};
      remaining-=n;
    }
  };
  static int height(const Tree &n) { return n?n->height:0; }
  static Tree make(RecoveryPageKey k,const Page &p,const Tree &l,const Tree &r,Work &w) {
    w.charge(sizeof(Node));
    ++w.nodes;
    return std::make_shared<const Node>(k,p,l,r,1+std::max(height(l),height(r)));
  }
  static Tree balance(RecoveryPageKey k,const Page &p,Tree l,Tree r,Work &w) {
    if(height(l)>height(r)+1) {
      if(height(l->right)>height(l->left)) {
        const Tree pivot=l->right;
        l=make(pivot->key,pivot->image,
               make(l->key,l->image,l->left,pivot->left,w),pivot->right,w);
      }
      return make(l->key,l->image,l->left,make(k,p,l->right,r,w),w);
    }
    if(height(r)>height(l)+1) {
      if(height(r->left)>height(r->right)) {
        const Tree pivot=r->left;
        r=make(pivot->key,pivot->image,pivot->left,
               make(r->key,r->image,pivot->right,r->right,w),w);
      }
      return make(r->key,r->image,make(k,p,l,r->left,w),r->right,w);
    }
    return make(k,p,l,r,w);
  }
  static Tree put(const Tree &n,RecoveryPageKey k,const Page &p,Work &w) {
    if(!n) return make(k,p,{}, {},w);
    if(k<n->key) return balance(n->key,n->image,put(n->left,k,p,w),n->right,w);
    if(n->key<k) return balance(n->key,n->image,n->left,put(n->right,k,p,w),w);
    return make(k,p,n->left,n->right,w);
  }
  static Page find(const Tree &root,RecoveryPageKey k) {
    const Node *n=root.get();
    while(n) {
      if(k<n->key) n=n->left.get();
      else if(n->key<k) n=n->right.get();
      else return n->image;
    }
    return {};
  }
 public:
  class Snapshot {
    friend class ImmutablePageStore;
    HeadPtr head_;
    explicit Snapshot(HeadPtr h):head_(std::move(h)) {}
   public:
    Snapshot()=default;
    uint64_t revision() const { return head_?head_->revision:0; }
    Page page(RecoveryPageKey key) const { return head_?find(head_->root,key):Page{}; }
    int directory_height() const { return head_?height(head_->root):0; }
  };
  struct Result {
    PagePublishResult status;
    size_t allocated_nodes=0, copied_bytes=0;
  };
  explicit ImmutablePageStore(RecoveryScope scope) {
    if(scope.valid()) head_=std::make_shared<const Head>(
        Head{std::make_shared<const Identity>(),scope,1,{}});
  }
  ImmutablePageStore(const ImmutablePageStore &)=delete;
  ImmutablePageStore &operator=(const ImmutablePageStore &)=delete;
  Snapshot snapshot() const { return Snapshot(std::atomic_load(&head_)); }
  /* Budget is cumulative requested staging bytes (including transient path
   * nodes); excludes allocator/control blocks and existing retained roots.
   * It is NOT a process-wide physical memory admission. Inputs must remain
   * stable for the synchronous call. One immutable publication or none. */
  Result publish(const Snapshot &expected,const std::vector<ImmutablePageEdit> &edits,
                 size_t budget=128*1024*1024)
  {
    auto current=std::atomic_load(&head_);
    if(!current || !expected.head_ || expected.head_->identity!=current->identity)
      return {PagePublishResult::Invalid};
    if(current!=expected.head_) return {PagePublishResult::Stale};
    if(current->revision==std::numeric_limits<uint64_t>::max() || edits.empty() ||
       edits.size()>65536) return {PagePublishResult::Invalid};
    Work w{budget};
    try {
      w.charge(edits.size()*sizeof(size_t));
      std::vector<size_t> order;
      order.reserve(edits.size());
      for(size_t i=0;i<edits.size();++i) order.push_back(i);
      std::sort(order.begin(),order.end(),[&](size_t a,size_t b) {
        return edits[a].key<edits[b].key;
      });
      for(size_t i=0;i<order.size();++i) {
        const auto &e=edits[order[i]];
        if((i && edits[order[i-1]].key==e.key) || !e.candidate || !e.independent ||
           e.candidate==e.independent || !e.candidate->valid(e.key.domain) ||
           !e.independent->valid(e.key.domain) || !e.candidate->exact(*e.independent))
          return {PagePublishResult::Invalid};
      }
      Tree root=current->root;
      bool changed=false;
      for(size_t i:order) {
        const auto &e=edits[i];
        const Page old=find(root,e.key);
        if(old && old->exact(*e.candidate)) continue;
        w.charge(sizeof(PageImage));
        w.charge(e.candidate->bytes.size());
        const Page sealed=std::make_shared<const PageImage>(*e.candidate);
        w.bytes+=sealed->bytes.size();
        root=put(root,e.key,sealed,w);
        changed=true;
      }
      if(!changed)
        return {std::atomic_load(&head_)==current?PagePublishResult::Unchanged:PagePublishResult::Stale};
      w.charge(sizeof(Head));
      HeadPtr next=std::make_shared<const Head>(
          Head{current->identity,current->scope,current->revision+1,std::move(root)});
      if(!std::atomic_compare_exchange_strong(&head_,&current,next))
        return {PagePublishResult::Stale,w.nodes,w.bytes};
      return {PagePublishResult::Published,w.nodes,w.bytes};
    }
    catch(const BudgetExceeded &) { return {PagePublishResult::Budget,w.nodes,w.bytes}; }
    catch(const std::bad_alloc &) { return {PagePublishResult::Allocation,w.nodes,w.bytes}; }
  }
  /* Restore an existing same-store historical root as a NEW revision.
   * Callers need an independent Undo transaction authorizing the full root;
   * this is a scratch mechanism, not native Undo policy. */
  PagePublishResult restore(const Snapshot &expected,const Snapshot &historical) {
    auto current=std::atomic_load(&head_);
    if(!current || !expected.head_ || !historical.head_ ||
       current->identity!=expected.head_->identity ||
       current->identity!=historical.head_->identity) return PagePublishResult::Invalid;
    if(current!=expected.head_) return PagePublishResult::Stale;
    if(current->revision==std::numeric_limits<uint64_t>::max()) return PagePublishResult::Invalid;
    try {
      HeadPtr next=std::make_shared<const Head>(
          Head{current->identity,current->scope,current->revision+1,historical.head_->root});
      return std::atomic_compare_exchange_strong(&head_,&current,next)?
          PagePublishResult::Published:PagePublishResult::Stale;
    }
    catch(const std::bad_alloc &) { return PagePublishResult::Allocation; }
  }
};
}  // namespace blender::bke::multires_journal
