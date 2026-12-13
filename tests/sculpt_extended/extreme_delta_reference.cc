// SPDX-License-Identifier: GPL-2.0-or-later
// Detached, serial fixed-membership delta publication. No native GPU or master.
#include "extreme_residency_reference.hh"
#include <vector>
#include <cmath>
using namespace extreme_reference;
void check(bool b){if(!b)std::abort();}
struct Entry { Key key; U allocation; bool operator==(const Entry&)const=default; };
struct Slot { Entry value; U pin; };
struct Change { size_t slot; Entry expected, next; };
class Delta {
  Ledger &l_; std::vector<Slot> slots_; U generation_=0;
public:
  explicit Delta(Ledger &l):l_(l){}
  Delta(const Delta&)=delete; Delta& operator=(const Delta&)=delete;
  ~Delta(){for(auto &s:slots_)l_.unpin(s.pin,{});}
  U generation()const{return generation_;}
  const Entry& at(size_t i)const{return slots_.at(i).value;}
  // One initial directory build. Caller certifies complete, unique region set.
  bool init(const std::vector<Entry>& entries){
    if(generation_)return false;
    std::vector<Slot> staged;
    try{
      staged.reserve(entries.size());
      for(size_t i=0;i<entries.size();i++){
        auto &e=entries[i];if(i&&entries[i-1].key.region>=e.key.region)break;
        auto p=l_.pin(e.allocation,e.key);if(!p)break;
        staged.push_back({e,*p});
      }
    }catch(const std::bad_alloc&){}
    if(staged.size()!=entries.size()){for(auto &s:staged)l_.unpin(s.pin,{});return false;}
    slots_.swap(staged);generation_=1;return true;
  }
  // Exclusive serial reader interval is required. Changes must be sorted by slot.
  // fail_after is synthetic preparation fault injection, not actual GPU failure.
  bool replace(U expected,U next,const std::vector<Change>& changes,size_t cap,size_t fail_after=SIZE_MAX){
    if(!generation_||expected!=generation_||next<=expected||changes.size()>cap)return false;
    for(size_t i=0;i<changes.size();i++){
      auto &c=changes[i];if(c.slot>=slots_.size()||(i&&changes[i-1].slot>=c.slot)||!(slots_[c.slot].value==c.expected))return false;
      auto a=c.expected.key,b=c.next.key;
      if(a.owner!=b.owner||a.view!=b.view||a.layout!=b.layout||a.device!=b.device||a.region!=b.region)return false;
    }
    std::vector<Slot> staged;
    try{
      staged.reserve(changes.size());
      for(auto &c:changes){if(staged.size()==fail_after)break;auto p=l_.pin(c.next.allocation,c.next.key);if(!p)break;staged.push_back({c.next,*p});}
    }catch(const std::bad_alloc&){}
    if(staged.size()!=changes.size()){for(auto &s:staged)l_.unpin(s.pin,{});return false;}
    // No allocation in the publication phase. Old draw pins are external.
    for(size_t i=0;i<changes.size();i++)std::swap(slots_[changes[i].slot],staged[i]);
    generation_=next;
    for(auto &s:staged)l_.unpin(s.pin,{});
    return true;
  }
};
// Bounded ranking of caller-discovered candidates in object space. Symmetry
// inputs are already transformed swept segments; no global PBVH search here.
struct Vec { double x,y,z; };
struct Sweep { Vec a,b; double radius; };
struct Candidate { U region,bytes,staging; Vec center; double radius; };
bool finite(Vec a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);}
std::vector<U> predict(const std::vector<Sweep>& sweeps,const std::vector<Candidate>& candidates,
                       U budget,U resident,U headroom,U speculative,U live,size_t slots,size_t cap){
  if(sweeps.empty()||sweeps.size()>64||candidates.size()>cap||resident>budget||headroom>budget-resident||live>speculative)return {};
  for(auto s:sweeps)if(!finite(s.a)||!finite(s.b)||!std::isfinite(s.radius)||s.radius<0)return {};
  struct Rank{double t;Candidate c;};std::vector<Rank> ranks; ranks.reserve(candidates.size());
  for(auto c:candidates){
    if(!finite(c.center)||!std::isfinite(c.radius)||c.radius<0||!c.bytes)continue;
    double earliest=2;
    for(auto s:sweeps){
      double dx=s.b.x-s.a.x,dy=s.b.y-s.a.y,dz=s.b.z-s.a.z;
      double x=s.a.x-c.center.x,y=s.a.y-c.center.y,z=s.a.z-c.center.z;
      double a=dx*dx+dy*dy+dz*dz,b=x*dx+y*dy+z*dz,r=s.radius+c.radius,q=x*x+y*y+z*z-r*r;
      if(!std::isfinite(a)||!std::isfinite(b)||!std::isfinite(q))continue;
      if(q<=0){earliest=0;continue;}
      if(a<=0||b>=0)continue;
      double disc=b*b-a*q;if(!std::isfinite(disc)||disc<0)continue;
      double t=q/(-b+std::sqrt(disc));if(t>=0&&t<=1)earliest=std::min(earliest,t);
    }
    if(earliest<=1)ranks.push_back({earliest,c});
  }
  std::sort(ranks.begin(),ranks.end(),[](auto a,auto b){return a.t!=b.t?a.t<b.t:a.c.region<b.c.region;});
  U left=std::min(budget-resident-headroom,speculative-live);std::vector<U> out;
  for(auto r:ranks){auto c=r.c;if(out.size()>=slots)break;if(std::find(out.begin(),out.end(),c.region)!=out.end()||c.bytes>left||c.staging>left-c.bytes)continue;left-=c.bytes+c.staging;out.push_back(c.region);}
  return out;
}
int main(){
  constexpr size_t N=100000;Ledger l(N+10);std::vector<Entry> oracle;oracle.reserve(N);
  U fence=0;auto ready=[&](Key k){auto p=l.reserve(k,1,0);check(bool(p));check(l.submit(*p,++fence)&&l.advance(fence)&&l.publish(*p,k));return Entry{k,*p};};
  for(size_t i=0;i<N;i++)oracle.push_back(ready({1,2,3,4,5,6,U(i)+(1ull<<53)}));
  {Delta d(l);check(d.init(oracle));U seed=7;
  for(int n=0;n<2000;n++){
    seed=seed*6364136223846793005ull+1;size_t a=seed%(N-1),b=a+1;
    auto old=oracle[a];auto draw=l.pin(old.allocation,old.key);check(bool(draw));
    auto k=old.key;++k.geometry;auto x=ready(k);k=oracle[b].key;++k.attributes;auto y=ready(k);
    std::vector<Change> c={{a,old,x},{b,oracle[b],y}};U g=d.generation();
    check(!d.replace(g,g+1,c,1));check(!d.replace(g,g+1,c,2,1));
    check(d.generation()==g&&d.at(a)==old&&d.at(b)==oracle[b]);
    check(!d.replace(g-1,g+1,c,2));check(d.replace(g,g+1,c,2));
    check(l.retire(old.allocation)&&!l.reclaim(old.allocation));check(l.unpin(*draw,fence+1));check(!l.reclaim(old.allocation));check(l.advance(++fence)&&l.reclaim(old.allocation));
    check(l.retire(oracle[b].allocation)&&l.reclaim(oracle[b].allocation));oracle[a]=x;oracle[b]=y;check(l.used()==N);
  }
  for(size_t i=0;i<N;i++)check(d.at(i)==oracle[i]);}
  for(auto &e:oracle){check(l.retire(e.allocation)&&l.reclaim(e.allocation));}
  check(l.used()==0);
  std::vector<Sweep> sweeps={{{0,0,0},{10,0,0},1},{{0,10,0},{10,10,0},1}};
  std::vector<Candidate> c={{1,3,1,{8,0,0},0},{2,3,1,{2,10,0},0},{3,3,1,{1,5,0},0},{4,3,1,{0,0,0},0}};
  check(predict(sweeps,c,100,50,30,20,0,2,4)==std::vector<U>({4,2}));
  check(predict(sweeps,c,100,50,30,20,16,2,4)==std::vector<U>({4}));
  check(predict(sweeps,c,100,50,30,20,0,2,3).empty());
  check(predict({{{0,0,0},{0,0,0},1}},c,100,50,30,20,0,2,4)==std::vector<U>({4}));
  for(U i=0;i<2000;i++){auto r=predict(sweeps,c,100,i%101,i%41,20,i%21,3,4);if(!r.empty())check(i%101+i%41+4*r.size()<=100&&i%21+4*r.size()<=20);}
  // Idle eviction is explicitly caller-selected; pinned or in-flight pages refuse.
  for(U i=0;i<1000;i++){
    Ledger e(100);Key k{1,2,3,4,5,6,i};auto a=e.reserve(k,20,5);check(bool(a));
    check(!e.evict_idle(*a)&&e.used()==25);
    check(e.submit(*a,1)&&!e.evict_idle(*a));
    check(e.advance(1)&&e.publish(*a,k)&&e.used()==20);
    auto pin=e.pin(*a,k);check(bool(pin));check(!e.evict_idle(*a));
    check(e.unpin(*pin,3)&&!e.evict_idle(*a));
    check(e.advance(2)&&!e.evict_idle(*a));
    check(e.advance(3)&&e.evict_idle(*a)&&!e.evict_idle(*a)&&e.used()==0);
  }
  std::cout<<"PASS 100000 slots, 2000 delta replacements, 2000 prediction budget cases, 1000 idle eviction cases\n";
}
