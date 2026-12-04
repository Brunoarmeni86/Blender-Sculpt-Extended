// SPDX-License-Identifier: GPL-2.0-or-later
#include "vme_tile_cache.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <thread>
#include <atomic>
using namespace vme;
static CacheKey key(unsigned x=0,U64 payload=6){
  return {{1,2,3,4,5,payload,7,9},{0,x,0},32,6144,1};
}
constexpr U64 bytes=1089*sizeof(Surface);
static std::vector<Surface> data(float x=1.f){
  return std::vector<Surface>(1089,Surface{{x,2,3},{0,0,1},.5f});
}
static void invariant(TileCache &c){
  auto s=c.stats();assert(s.bytes+s.reserved<=s.budget);
}
int main(){
  TileCache c(2*bytes,2,key().binding);
  auto a=c.acquire(key());assert(a.status==CacheStatus::reserved);
  auto old=*a.ticket;
  assert(c.acquire(key()).status==CacheStatus::busy);
  auto p=c.publish(old,key().binding,data());
  assert(p.status==CacheStatus::published && p.lease->size()==1089);
  auto hit=c.acquire(key());assert(hit.status==CacheStatus::hit && hit.lease==p.lease);
  auto b=c.acquire(key(1));assert(b.status==CacheStatus::reserved);
  assert(c.acquire(key(2)).status==CacheStatus::budget);
  assert(!c.set_budget(bytes));
  invariant(c);
  assert(c.abandon(*b.ticket));
  p.lease.reset();hit.lease.reset();
  auto d=c.acquire(key(2));assert(d.status==CacheStatus::reserved);
  auto q=c.publish(*d.ticket,key(2).binding,data(2));
  assert(q.status==CacheStatus::published);
  auto e=c.acquire(key(3));assert(e.status==CacheStatus::reserved);
  assert(c.stats().evictions==1);
  assert(c.publish(old,key().binding,data()).status==CacheStatus::stale);
  c.retire(key().binding);
  assert(c.stats().reserved==bytes && c.stats().bytes==bytes);
  assert(c.acquire(key(2)).status==CacheStatus::stale);
  assert(c.publish(*e.ticket,key(3).binding,data()).status==CacheStatus::stale);
  assert((*q.lease)[0].position[0]==2.f);
  assert(!c.set_budget(0));
  q.lease.reset();assert(c.set_budget(0));assert(c.stats().bytes==0);
  assert(c.set_budget(bytes));
  assert(c.acquire(key()).status==CacheStatus::stale);
  assert(c.advance(key(0,7).binding,2));
  assert(!c.advance(key().binding,1));
  assert(c.acquire(key()).status==CacheStatus::stale);
  auto n=c.acquire(key(0,7));assert(n.status==CacheStatus::reserved);
  auto bad=data();bad[0].mask=std::numeric_limits<float>::quiet_NaN();
  assert(c.publish(*n.ticket,key(0,7).binding,std::move(bad)).status==CacheStatus::invalid);
  assert(c.stats().reserved==0);
  auto retry=c.acquire(key(0,7));assert(retry.status==CacheStatus::reserved);
  assert(c.publish(*n.ticket,key(0,7).binding,data()).status==CacheStatus::stale);
  assert(c.abandon(*retry.ticket));assert(!c.abandon(*retry.ticket));
  auto badkey=key();badkey.tile.x=99;
  assert(c.acquire(badkey).status==CacheStatus::invalid);
  // Concurrent readers cannot evict each other's pinned payload; a single
  // reservation winner is selected under lock, other readers see busy.
  TileCache shared(bytes,1,key().binding);
  std::atomic<unsigned> winners{0},busy{0};
  std::vector<std::thread> threads;
  std::mutex ticket_mutex;std::optional<Reservation> ticket;
  for(unsigned i=0;i<8;++i)threads.emplace_back([&]{
    auto r=shared.acquire(key());
    if(r.status==CacheStatus::reserved){
      ++winners;std::lock_guard<std::mutex> l(ticket_mutex);ticket=r.ticket;
    }else if(r.status==CacheStatus::busy)++busy;
  });
  for(auto &t:threads)t.join();
  assert(winners==1 && busy==7 && ticket);
  auto ready=shared.publish(*ticket,key().binding,data());
  assert(ready.status==CacheStatus::published);ready.lease.reset();
  threads.clear();std::atomic<unsigned> reads{0};
  for(unsigned i=0;i<8;++i)threads.emplace_back([&]{
    for(unsigned k=0;k<1000;++k){
      auto r=shared.acquire(key());
      assert(r.status==CacheStatus::hit && (*r.lease)[0].position[0]==1.f);++reads;
      invariant(shared);
    }
  });
  for(auto &t:threads)t.join();
  assert(reads==8000 && shared.stats().hits==8000);
  // Same key and serial in two different caches must not authorize completion.
  TileCache first(bytes,1,key().binding),second(bytes,1,key().binding);
  auto f=first.acquire(key()),g=second.acquire(key());
  assert(first.publish(*g.ticket,key().binding,data()).status==CacheStatus::stale);
  assert(!first.abandon(*g.ticket));
  assert(first.abandon(*f.ticket) && second.abandon(*g.ticket));
  // Advance while a producer and a reader are active: preserve their charges.
  TileCache epochs(2*bytes,2,key().binding);
  auto x=epochs.acquire(key());auto y=epochs.acquire(key(1));
  auto pinned=epochs.publish(*x.ticket,key().binding,data());
  assert(epochs.advance(key(0,7).binding,2));
  assert(epochs.acquire(key()).status==CacheStatus::stale);
  assert(epochs.acquire(key(0,7)).status==CacheStatus::budget);
  assert(epochs.publish(*y.ticket,key(1).binding,data()).status==CacheStatus::stale);
  assert(epochs.acquire(key(0,7)).status==CacheStatus::reserved);
  assert((*pinned.lease)[0].position[0]==1.f);invariant(epochs);
  // Lease owns the data even after cache destruction.
  TileLease lease;
  {TileCache temp(bytes,1,key().binding);auto r=temp.acquire(key());
   lease=temp.publish(*r.ticket,key().binding,data(9)).lease;}
  assert(lease && (*lease)[0].position[0]==9.f);
  std::cout<<"VME_CACHE_PASS concurrent_hits="<<reads<<" payload_bytes="<<bytes<<" native=0\n";
}
