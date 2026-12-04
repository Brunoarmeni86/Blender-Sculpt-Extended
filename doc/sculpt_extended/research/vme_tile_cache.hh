// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* Research VME03-A: read-only host residency. Payload bytes and slot count
 * are bounded, not allocator overhead or producer scratch. A lease is a copy
 * of an immutable shared pointer, so it remains valid after cache destruction.
 * Native master ownership is outside this class. */
#include "vme_stitched_query.hh"
#include <list>
#include <memory>
#include <mutex>

namespace vme {
struct CacheKey {
  Binding binding;
  Tile tile;
  unsigned tile_cells;
  U64 grids,policy;
  bool operator==(const CacheKey &b)const{
    return binding==b.binding && tile.grid==b.tile.grid && tile.x==b.tile.x &&
           tile.y==b.tile.y && tile_cells==b.tile_cells && grids==b.grids && policy==b.policy;
  }
};
struct CacheHash {
  std::size_t operator()(const CacheKey &k)const noexcept{
    U64 h=0xcbf29ce484222325ULL;
    for(U64 v:{k.binding.owner,k.binding.modifier,k.binding.topology,k.binding.layout,
      k.binding.storage,k.binding.payload,k.binding.evaluator,U64(k.binding.level),
      k.tile.grid,U64(k.tile.x),U64(k.tile.y),U64(k.tile_cells),k.grids,k.policy}){
      h^=v;h*=1099511628211ULL;
    }
    return std::size_t(h);
  }
};
enum class CacheStatus {hit,reserved,busy,budget,invalid,stale,published,allocation_failed};
using TileLease=std::shared_ptr<const std::vector<Surface>>;
struct Reservation {CacheKey key;U64 serial,bytes,count;std::shared_ptr<const int> pool;};
struct Acquire {CacheStatus status;TileLease lease;std::optional<Reservation> ticket;};
struct CacheStats {U64 budget,bytes,reserved,slots,hits,misses,evictions,refusals;};
class TileCache {
  struct Entry {
    U64 serial=0,bytes=0,count=0;
    bool loading=true,retired=false;
    TileLease lease;
    std::list<CacheKey>::iterator lru;
  };
  mutable std::mutex mutex_;
  U64 budget_,max_slots_,bytes_=0,reserved_=0,serial_=0,hits_=0,misses_=0,evictions_=0,refusals_=0;
  // One explicitly admitted immutable snapshot per pool. Advancing the
  // snapshot is a trusted caller operation; native epoch authority remains external.
  Binding active_;
  U64 epoch_=1;
  bool active_valid_=true;
  const std::shared_ptr<const int> identity_=std::make_shared<const int>(0);
  std::list<CacheKey> lru_; // front most recent
  std::unordered_map<CacheKey,Entry,CacheHash> map_;
  using It=decltype(map_)::iterator;
  bool evictable(const Entry &e)const{return !e.loading && e.lease.use_count()==1;}
  void erase(It i){
    if(i->second.loading)reserved_-=i->second.bytes;
    else bytes_-=i->second.bytes;
    lru_.erase(i->second.lru);map_.erase(i);
  }
  void collect(){
    for(auto i=map_.begin();i!=map_.end();){
      if(i->second.retired && evictable(i->second)){auto old=i++;erase(old);}
      else ++i;
    }
  }
  bool room(U64 bytes){
    if(bytes>budget_ || !max_slots_)return false;
    U64 available=budget_-bytes_-reserved_,slots=map_.size();
    // Plan admission before evicting any clean entry.
    if(available>=bytes && slots<max_slots_)return true;
    for(auto i=lru_.rbegin();i!=lru_.rend();++i){
      auto &e=map_.at(*i);
      if(evictable(e)){available+=e.bytes;--slots;}
      if(available>=bytes && slots<max_slots_)break;
    }
    if(available<bytes || slots>=max_slots_)return false;
    while(budget_-bytes_-reserved_<bytes || map_.size()>=max_slots_){
      auto i=lru_.rbegin();
      for(;i!=lru_.rend();++i)if(evictable(map_.at(*i)))break;
      auto m=map_.find(*i);erase(m);++evictions_;
    }
    return true;
  }
  bool matches(It i,const Reservation &r)const{
    return r.pool==identity_ && i!=map_.end() && i->second.loading && i->second.serial==r.serial &&
      i->second.bytes==r.bytes && i->second.count==r.count;
  }
 public:
  TileCache(U64 budget,U64 max_slots,Binding active):budget_(budget),max_slots_(max_slots),active_(active){
    if(!active.valid())throw std::invalid_argument("invalid cache snapshot");
  }
  TileCache(const TileCache &)=delete;
  TileCache &operator=(const TileCache &)=delete;
  // Speculative misses may use free capacity only, never evict demand data.
  Acquire acquire(const CacheKey &key,bool allow_eviction=true){
    std::lock_guard<std::mutex> lock(mutex_);
    auto layout=Layout::make(key.grids,key.binding.level,key.tile_cells);
    if(!layout || !key.binding.valid() || !key.policy)return {CacheStatus::invalid,{},{}};
    auto r=layout->rect(key.tile);
    U64 count,bytes;
    if(!r || !mul(r->x1-r->x0+1,r->y1-r->y0+1,count) ||
       !mul(count,sizeof(Surface),bytes))return {CacheStatus::invalid,{},{}};
    if(!active_valid_ || !(key.binding==active_))return {CacheStatus::stale,{},{}};
    collect();
    auto i=map_.find(key);
    if(i!=map_.end()){
      if(i->second.retired)return {CacheStatus::stale,{},{}};
      if(i->second.loading)return {CacheStatus::busy,{},{}};
      lru_.splice(lru_.begin(),lru_,i->second.lru);++hits_;
      return {CacheStatus::hit,i->second.lease,{}};
    }
    ++misses_;
    if(serial_==std::numeric_limits<U64>::max() ||
       (!allow_eviction && (bytes>budget_-bytes_-reserved_ || map_.size()>=max_slots_)) ||
       (allow_eviction && !room(bytes))){
      ++refusals_;return {CacheStatus::budget,{},{}};
    }
    try{
      lru_.push_front(key);
      try{
        map_.emplace(key,Entry{++serial_,bytes,count,true,false,{},lru_.begin()});
      }catch(...){lru_.pop_front();throw;}
      reserved_+=bytes;
      return {CacheStatus::reserved,{},Reservation{key,serial_,bytes,count,identity_}};
    }catch(const std::bad_alloc &){return {CacheStatus::allocation_failed,{},{}};}
    catch(const std::length_error &){return {CacheStatus::allocation_failed,{},{}};}
  }
  // Ticket is single-use; old completion cannot overwrite a newer load.
  // Caller must still hold the immutable native snapshot. observed is the
  // producer's current binding, not a native lease.
  Acquire publish(const Reservation &r,Binding observed,std::vector<Surface> values){
    std::lock_guard<std::mutex> lock(mutex_);
    auto i=map_.find(r.key);
    if(!matches(i,r))return {CacheStatus::stale,{},{}};
    auto &e=i->second;
    auto reject=[&](CacheStatus status){
      // Destroy the moved-in payload before releasing its reservation.
      std::vector<Surface>().swap(values);erase(i);return Acquire{status,{},{}};
    };
    if(e.retired || !active_valid_ || !(active_==r.key.binding) || !(observed==r.key.binding))return reject(CacheStatus::stale);
    if(values.size()!=r.count || values.capacity()!=r.count){
      return reject(CacheStatus::invalid);
    }
    for(const auto &v:values)if(!finite(v.position)||!finite(v.normal)||!std::isfinite(v.mask)){
      return reject(CacheStatus::invalid);
    }
    try{
      // Move only; no second payload copy. Caller must not retain mutable aliases.
      e.lease=std::make_shared<const std::vector<Surface>>(std::move(values));
    }catch(const std::bad_alloc &){return reject(CacheStatus::allocation_failed);}
    e.loading=false;reserved_-=e.bytes;bytes_+=e.bytes;
    lru_.splice(lru_.begin(),lru_,e.lru);
    return {CacheStatus::published,e.lease,{}};
  }
  bool abandon(const Reservation &r){
    std::lock_guard<std::mutex> lock(mutex_);
    auto i=map_.find(r.key);if(!matches(i,r))return false;
    erase(i);return true;
  }
  // Retire old binding. In-flight allocations retain their reservations
  // until producer completes/abandons; pinned payloads remain accounted.
  void retire(const Binding &binding){
    std::lock_guard<std::mutex> lock(mutex_);
    if(active_==binding)active_valid_=false;
    for(auto &p:map_)if(p.first.binding==binding)p.second.retired=true;
    collect();
  }
  // Monotonic caller epoch and never-reused Binding are required. No old
  // snapshot can be reacquired merely because its last tile was evicted.
  bool advance(Binding next,U64 epoch){
    std::lock_guard<std::mutex> lock(mutex_);
    if(!next.valid() || epoch<=epoch_ || next==active_)return false;
    // One owner/modifier per pool; replace pool on owner identity change.
    if(next.owner!=active_.owner || next.modifier!=active_.modifier)return false;
    for(auto &p:map_)p.second.retired=true;
    active_=next;epoch_=epoch;active_valid_=true;collect();return true;
  }
  bool set_budget(U64 budget){
    std::lock_guard<std::mutex> lock(mutex_);
    collect();
    U64 keep=bytes_+reserved_;
    for(auto &p:map_)if(evictable(p.second))keep-=p.second.bytes;
    if(keep>budget)return false;
    while(bytes_+reserved_>budget){
      auto i=lru_.rbegin();
      for(;i!=lru_.rend();++i)if(evictable(map_.at(*i)))break;
      erase(map_.find(*i));++evictions_;
    }
    budget_=budget;return true;
  }
  bool admits(Binding b)const{
    std::lock_guard<std::mutex> lock(mutex_);return active_valid_ && active_==b;
  }
  CacheStats stats()const{
    std::lock_guard<std::mutex> lock(mutex_);
    return {budget_,bytes_,reserved_,U64(map_.size()),hits_,misses_,evictions_,refusals_};
  }
};
} // namespace vme
