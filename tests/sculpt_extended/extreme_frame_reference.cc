// SPDX-License-Identifier: GPL-2.0-or-later
// Serial detached reference; includes the existing residency ledger, not a second allocator.
#define main residency_reference_tests
#include "extreme_gpu_residency_reference.cc"
#undef main
#include <vector>
#include <set>
using namespace extreme_reference;
void check(bool v){if(!v)std::abort();}
struct Entry { Key key; U allocation; bool operator==(const Entry&)const=default; };
struct Frame { U generation=0; std::vector<Entry> entries; std::vector<U> pins; };
// One viewport. Caller certifies complete visible set, seams, LOD and real source lease.
// A failed update retains the previous frame, which is not an edit/pick authority.
class Publisher {
  Ledger &ledger_; Frame active_; U view_; U max_entries_;
public:
  Publisher(Ledger &l,U view,U cap):ledger_(l),view_(view),max_entries_(cap){}
  Publisher(const Publisher&)=delete;
  Publisher& operator=(const Publisher&)=delete;
  ~Publisher(){for(U p:active_.pins)ledger_.unpin(p,{});}
  const Frame& active()const{return active_;}
  bool replace(U expected,U next,const std::vector<Key>& required,const std::vector<Entry>& proposed){
    if(expected!=active_.generation||next<=expected||required.size()!=proposed.size()||required.size()>max_entries_)return false;
    Frame staged;staged.generation=next;
    try{
      staged.entries=proposed;staged.pins.reserve(proposed.size());
      std::set<U> regions;
      for(size_t i=0;i<required.size();++i){
        if(required[i].view!=view_||!(required[i]==proposed[i].key)||!regions.insert(required[i].region).second)return false;
      }
      for(auto &e:proposed){auto p=ledger_.pin(e.allocation,e.key);if(!p){for(U t:staged.pins)ledger_.unpin(t,{});return false;}staged.pins.push_back(*p);}
    }catch(const std::bad_alloc&){for(U t:staged.pins)ledger_.unpin(t,{});return false;}
    // Serial no-allocation exchange. No old draw pins are released here.
    std::swap(active_,staged);
    for(U t:staged.pins)ledger_.unpin(t,{});
    return true;
  }
  // Draw pin list is separately owned by caller until actual submission fence known.
  std::optional<std::vector<U>> begin_draw(){
    std::vector<U> pins;
    try{pins.reserve(active_.entries.size());for(auto &e:active_.entries){auto p=ledger_.pin(e.allocation,e.key);if(!p){for(U t:pins)ledger_.unpin(t,{});return {}; }pins.push_back(*p);}}
    catch(const std::bad_alloc&){for(U t:pins)ledger_.unpin(t,{});return {};}
    return pins;
  }
};
// Optional prefetch admission against independent headroom. Outstanding speculative
// bytes include submitted and retired-but-not-reclaimed allocations. No eviction credit.
struct Candidate { U region, bytes, staging; };
std::vector<U> prefetch(U budget,U resident,U urgent_headroom,U speculative_cap,U speculative_live,U slots,const std::vector<Candidate>& ranked){
  std::vector<U> out;std::set<U> seen;
  if(resident>budget||urgent_headroom>budget-resident||speculative_live>speculative_cap)return out;
  U left=std::min(budget-resident-urgent_headroom,speculative_cap-speculative_live);
  for(auto c:ranked){if(out.size()>=slots)break;if(!seen.insert(c.region).second||!c.bytes||c.bytes>left||c.staging>left-c.bytes)continue;left-=c.bytes+c.staging;out.push_back(c.region);}
  return out;
}
int main(){
  for(U i=1;i<=2000;++i){
    Ledger l(100);Key a{1,2,3,4,5,6,7},b=a;b.region=8;Key c=a;++c.geometry;
    auto ready=[&](Key k,U f){auto p=l.reserve(k,20,5);check(bool(p));check(l.submit(*p,f)&&l.advance(f)&&l.publish(*p,k));return *p;};
    U x=ready(a,1),y=ready(b,2),z=ready(c,3);
    {Publisher p(l,2,4);check(p.replace(0,1,{a,b},{{a,x},{b,y}}));auto draw=p.begin_draw();check(draw&&draw->size()==2);
    auto before=p.active().entries;
    check(!p.replace(1,2,{c,b},{{c,z},{b,999}}));check(p.active().generation==1&&p.active().entries==before);
    check(!p.replace(1,2,{a,a},{{a,x},{a,x}}));check(!p.replace(0,2,{c,b},{{c,z},{b,y}}));
    check(p.replace(1,2,{c,b},{{c,z},{b,y}}));check(p.active().entries[0].allocation==z);
    check(l.retire(x)&&!l.reclaim(x));for(U t:*draw)check(l.unpin(t,5+i%2));
    check(l.advance(4)&&!l.reclaim(x));check(l.advance(6)&&l.reclaim(x));
    check(l.used()==40);}
    check(l.retire(y)&&l.reclaim(y)&&l.retire(z)&&l.reclaim(z)&&l.used()==0);
  }
  check(prefetch(100,50,30,30,0,3,{{1,10,5},{2,5,0},{3,1,0}})==std::vector<U>({1,2}));
  check(prefetch(100,50,51,30,0,3,{{1,1,0}}).empty());
  check(prefetch(100,50,0,30,25,3,{{1,6,0},{2,4,1}})==std::vector<U>({2}));
  check(prefetch(100,0,0,100,0,3,{{1,UINT64_MAX,1},{2,1,1},{2,1,1}})==std::vector<U>({2}));
  for(U n=0;n<2000;++n){U used=n%101,head=n%37,live=n%21;auto q=prefetch(100,used,head,20,live,2,{{1,5,2},{2,3,1},{3,1,1}});U sum=0;for(U id:q)sum+=id==1?7:id==2?4:2;check(q.size()<=2);if(!q.empty())check(used+head+sum<=100&&live+sum<=20);}
  std::cout<<"PASS: 2000 frame replacements, 2000 prefetch budget scenarios\n";
}
