// SPDX-License-Identifier: GPL-2.0-or-later
// Detached serial E06-G: one ledger/device lifetime, no native GPU callbacks.
#include "extreme_residency_reference.hh"
using namespace extreme_reference;
void check(bool b) { if (!b) std::abort(); }
struct Ticket { U region, allocation; bool operator==(const Ticket&) const = default; };
enum class State { Queued, Submitted, Cancelled };
struct Job { Key key; Ticket ticket; State state; U fence=0; };
class Pending {
  Ledger &ledger_; U cap_; bool closed_=false; std::map<U,Job> jobs_;
  auto find(Ticket t) {
    auto i=jobs_.find(t.region);
    return i!=jobs_.end() && i->second.ticket==t ? i : jobs_.end();
  }
public:
  Pending(Ledger &l,U cap):ledger_(l),cap_(cap){}
  Pending(const Pending&)=delete; Pending& operator=(const Pending&)=delete;
  bool drained()const{return jobs_.empty();}
  std::optional<Ticket> queue(Key k,U bytes,U staging){
    if(closed_||jobs_.size()>=cap_||jobs_.contains(k.region))return {};
    auto id=ledger_.reserve(k,bytes,staging);if(!id)return {};
    Ticket t{k.region,*id};
    try{jobs_.emplace(k.region,Job{k,t,State::Queued});}
    catch(const std::bad_alloc&){ledger_.retire(*id);ledger_.reclaim(*id);return {};}
    return t;
  }
  bool submit(Ticket t,U fence){auto i=find(t);
    if(closed_||i==jobs_.end()||i->second.state!=State::Queued||!ledger_.submit(t.allocation,fence))return false;
    i->second.state=State::Submitted;i->second.fence=fence;return true;
  }
  bool cancel(Ticket t){auto i=find(t);
    if(i==jobs_.end()||i->second.state==State::Cancelled||!ledger_.retire(t.allocation))return false;
    i->second.state=State::Cancelled;return true;
  }
  bool collect(Ticket t){auto i=find(t);
    if(i==jobs_.end()||i->second.state!=State::Cancelled||!ledger_.reclaim(t.allocation))return false;
    jobs_.erase(i);return true;
  }
  std::optional<U> complete(Ticket t,U fence,Key current){auto i=find(t);
    if(closed_||i==jobs_.end()||i->second.state!=State::Submitted||i->second.fence!=fence||fence>ledger_.completed())return {};
    if(!(i->second.key==current)){cancel(t);return {};}
    if(!ledger_.publish(t.allocation,current))return {};
    jobs_.erase(i);return t.allocation;
  }
  // Explicit shutdown protocol; retain cancelled jobs until actual completion.
  void close(){closed_=true;for(auto &p:jobs_)if(p.second.state!=State::Cancelled)cancel(p.second.ticket);}
};
int main(){
  for(U n=0;n<2000;n++){
    Ledger l(100);Pending p(l,2);Key k{1,2,3,4,5,6,n};
    auto a=p.queue(k,20,5);check(bool(a));check(p.submit(*a,1));
    check(p.cancel(*a)&&!p.collect(*a));check(l.advance(1)&&p.collect(*a));
    auto b=p.queue(k,20,5);check(b&&b->allocation!=a->allocation);check(p.submit(*b,2));
    check(!p.cancel(*a)&&!p.collect(*a)&&!p.complete(*a,1,k));
    check(!p.complete(*b,1,k)&&!p.complete(*b,2,k)&&l.used()==25);
    check(l.advance(2));auto id=p.complete(*b,2,k);check(id&&*id==b->allocation);
    check(!p.complete(*b,2,k)&&p.drained());check(l.evict_idle(*id)&&l.used()==0);
    auto c=p.queue(k,20,5);check(c&&p.submit(*c,3));Key newer=k;++newer.geometry;
    check(l.advance(3)&&!p.complete(*c,3,newer)&&p.collect(*c)&&l.used()==0);
    auto d=p.queue(k,20,5);k.region++;auto e=p.queue(k,20,5);
    check(d&&e&&p.submit(*e,4));p.close();p.close();
    check(!p.queue(k,1,0)&&!p.submit(*d,5)&&!p.complete(*e,4,k));
    check(p.collect(*d)&&!p.collect(*e)&&!p.drained()&&l.used()==25);
    check(l.advance(4)&&p.collect(*e)&&p.drained()&&l.used()==0);
  }
  std::cout<<"PASS 2000 ticket reuse, stale callback and shutdown scenarios\n";
}
