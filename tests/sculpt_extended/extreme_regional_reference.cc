// SPDX-License-Identifier: GPL-2.0-or-later
// Detached E06-F/E02: bounded tree traversal, exact copy and cancellation.
#include "extreme_residency_reference.hh"
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <vector>
using namespace extreme_reference;
void check(bool b){if(!b)std::abort();}
struct Box { double lo,hi; }; // 1-D fixture, not native PBVH bounds.
struct Query { std::vector<U> regions; U visits=0; };
std::optional<Query> discover(const std::vector<Box>& tree,U leaves,Box q,U visits,U cap){
  if(!leaves||leaves>SIZE_MAX/2||tree.size()!=2*leaves||!std::isfinite(q.lo)||!std::isfinite(q.hi)||q.lo>q.hi)return {};
  Query out;
  try{
    std::vector<U> stack{1};
    while(!stack.empty()){
      U i=stack.back();stack.pop_back();if(out.visits==visits)return {}; ++out.visits;
      Box b=tree[i];if(!std::isfinite(b.lo)||!std::isfinite(b.hi)||b.lo>b.hi)return {};
      if(b.hi<q.lo||b.lo>q.hi)continue;
      if(i>=leaves){if(out.regions.size()==cap)return {};out.regions.push_back(i-leaves);}
      else{stack.push_back(i*2+1);stack.push_back(i*2);}
    }
  }catch(const std::bad_alloc&){return {};}
  return out;
}
using Sample=std::array<float,3>;
// Mock dense backing with a real shared/exclusive mutex. Native CCG is NOT
// protected by this mutex; adapt only under an independently proven lease.
class Dense {
  mutable std::shared_mutex mutex_; Key key_; std::vector<Sample> data_;
public:
  Dense(Key key,std::vector<Sample> data):key_(key),data_(std::move(data)){}
  bool copy(Key expected,U first,U count,U bytes,std::vector<Sample>& out)const{
    std::shared_lock lock(mutex_);
    if(!(expected==key_)||first>data_.size()||count>data_.size()-first||count>bytes/sizeof(Sample))return false;
    try{std::vector<Sample> next(static_cast<size_t>(count));
      if(count)std::memcpy(next.data(),data_.data()+first,size_t(count)*sizeof(Sample));
      out.swap(next);return true;
    }catch(const std::bad_alloc&){return false;}
  }
  bool write(U index,Sample value){std::unique_lock lock(mutex_);if(index>=data_.size()||key_.geometry==max_u)return false;data_[index]=value;++key_.geometry;return true;}
};
enum class JobPhase { Queued, Submitted, Cancelled };
struct Job { Key key; U allocation; JobPhase phase; };
class Pending {
  Ledger &ledger_; U cap_; std::map<U,Job> jobs_;
public:
  Pending(Ledger &l,U cap):ledger_(l),cap_(cap){}
  bool queue(Key key,U bytes,U staging){
    if(jobs_.size()>=cap_||jobs_.contains(key.region))return false;
    auto id=ledger_.reserve(key,bytes,staging);if(!id)return false;
    try{jobs_.emplace(key.region,Job{key,*id,JobPhase::Queued});}
    catch(const std::bad_alloc&){ledger_.retire(*id);ledger_.reclaim(*id);return false;}return true;
  }
  bool submit(U region,U fence){auto i=jobs_.find(region);if(i==jobs_.end()||i->second.phase!=JobPhase::Queued||!ledger_.submit(i->second.allocation,fence))return false;i->second.phase=JobPhase::Submitted;return true;}
  bool cancel(U region){auto i=jobs_.find(region);if(i==jobs_.end()||i->second.phase==JobPhase::Cancelled)return false;ledger_.retire(i->second.allocation);i->second.phase=JobPhase::Cancelled;return true;}
  bool collect(U region){auto i=jobs_.find(region);if(i==jobs_.end()||i->second.phase!=JobPhase::Cancelled||!ledger_.reclaim(i->second.allocation))return false;jobs_.erase(i);return true;}
  // Caller establishes current source identity; no stale completion accepted.
  std::optional<U> complete(U region,Key current){auto i=jobs_.find(region);if(i==jobs_.end()||i->second.phase!=JobPhase::Submitted)return {};
    if(!(i->second.key==current)){cancel(region);return {};}
    if(!ledger_.publish(i->second.allocation,current))return {};
    U id=i->second.allocation;jobs_.erase(i);return id;
  }
};
int main(){
  constexpr U N=65536;std::vector<Box> tree(2*N);
  for(U i=0;i<N;i++)tree[N+i]={double(i),double(i)+0.75};
  for(U i=N-1;i>0;i--)tree[i]={tree[2*i].lo,tree[2*i+1].hi};
  U max_visits=0;
  for(U i=0;i<2000;i++){
    U start=(i*7919)%(N-16);Box q{double(start)+0.25,double(start+7)+0.25};
    auto r=discover(tree,N,q,128,16);check(bool(r));max_visits=std::max(max_visits,r->visits);
    std::vector<U> oracle;for(U j=0;j<N;j++)if(tree[N+j].lo<=q.hi&&tree[N+j].hi>=q.lo)oracle.push_back(j);
    check(r->regions==oracle&&oracle.size()==8);check(!discover(tree,N,q,128,7));check(!discover(tree,N,q,1,16));
  }
  Key key{1,2,3,4,5,6,7};std::vector<Sample> input(8192);
  for(size_t i=0;i<input.size();i++)input[i]={float(i),-0.0f,std::bit_cast<float>(uint32_t(0x7fc00000u+(i%256)))};
  Dense d(key,input);std::vector<Sample> out;
  for(U i=0;i<2000;i++){
    U first=(i*23)%(input.size()-32);check(d.copy(key,first,32,32*sizeof(Sample),out));check(out.size()==32&&!std::memcmp(out.data(),input.data()+first,32*sizeof(Sample)));
    check(!d.copy(key,first,32,32*sizeof(Sample)-1,out));check(!std::memcmp(out.data(),input.data()+first,32*sizeof(Sample)));
  }
  check(d.write(0,{1,2,3}));check(!d.copy(key,0,1,12,out));++key.geometry;check(d.copy(key,0,1,12,out)&&out[0]==Sample{1,2,3});check(!d.copy(key,max_u,1,12,out));
  for(U i=0;i<2000;i++){
    Ledger l(100);Pending p(l,2);check(p.queue(key,20,10)&&!p.queue(key,20,10));
    check(p.cancel(key.region)&&p.collect(key.region)&&l.used()==0);
    check(p.queue(key,20,10)&&p.submit(key.region,1));Key stale=key;++stale.geometry;
    check(!p.complete(key.region,stale)&&!p.collect(key.region)&&l.used()==30);
    check(l.advance(1)&&p.collect(key.region)&&l.used()==0);
    check(p.queue(stale,20,10)&&p.submit(stale.region,2));check(!p.complete(stale.region,stale));
    check(l.advance(2));auto id=p.complete(stale.region,stale);check(id&&l.used()==20);check(l.evict_idle(*id)&&l.used()==0);
  }
  std::cout<<"PASS 2000 tree queries, 2000 exact copies, 2000 queue lifecycles; max visits "<<max_visits<<" / "<<2*N-1<<'\n';
}
