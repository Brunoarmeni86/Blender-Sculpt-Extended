/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_sparse_shadow_locks.hh"
#include "BKE_multires_sparse_prewrite.hh"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>

using namespace blender::bke::multires_journal;
using P=PrewritePosition;
static constexpr Scope scope{1,2,3,7,128,2};
static void check(bool b) { if (!b) std::abort(); }

struct Fixture {
  SparseShadowLocks locks;
  std::mutex meta;
  SparsePrewrite storage;
  P live[128][2]{};
  bool parallel;
  explicit Fixture(bool p, uint64_t budget=SparsePrewrite::default_budget):parallel(p) {
    check(storage.arm_clean(scope,budget));
  }
  template<typename Mutate> void write(int a,int b,const Mutate &mutate) {
    SparseShadowLocks::Lease lease(locks,meta,true,parallel,a,b);
    lease.capture([&]{
      storage.capture_before(scope,a,live[a],2);
      if(a!=b) storage.capture_before(scope,b,live[b],2);
    });
    mutate();
  }
};
int main(){
  for(bool parallel:{false,true}){
    Fixture f(parallel);
    std::thread a([&]{for(int i=0;i<1000;++i)f.write(1,1,[&]{++f.live[1][0][0];});});
    std::thread b([&]{for(int i=0;i<1000;++i)f.write(1,1,[&]{++f.live[1][0][0];});});
    a.join();b.join();
    check(f.live[1][0][0]==2000 && f.storage.captured_count()==1);
    check(f.storage.original(1)[0][0]==0);
  }
  {
    Fixture f(true);
    std::promise<void> entered,release,other;
    auto ready=entered.get_future(),proceed=release.get_future(),done=other.get_future();
    std::thread a([&]{f.write(1,1,[&]{entered.set_value();proceed.wait();f.live[1][0][0]=1;});});
    ready.wait();
    std::thread b([&]{f.write(2,2,[&]{f.live[2][0][0]=2;});other.set_value();});
    check(done.wait_for(std::chrono::seconds(5))==std::future_status::ready);
    release.set_value();a.join();b.join();
    check(f.storage.captured_count()==2 && f.storage.original(2)[0][0]==0);
  }
  {
    Fixture f(true);
    auto pair=[&](int a,int b){for(int i=0;i<1000;++i)f.write(a,b,[&]{
      ++f.live[a][0][0];++f.live[b][1][0];});};
    std::thread a([&]{pair(1,2);}),b([&]{pair(2,1);});
    a.join();b.join();
    check(f.live[1][0][0]==1000 && f.live[1][1][0]==1000);
    check(f.live[2][0][0]==1000 && f.live[2][1][0]==1000);
    f.write(1,65,[&]{++f.live[65][0][0];});
    check(f.storage.original(65)[0][0]==0);
  }
  {
    Fixture f(true,24);
    f.write(1,2,[&]{f.live[1][0][0]=1;f.live[2][0][0]=2;});
    check(f.storage.failure()==PrewriteFailure::Budget);
    check(f.live[1][0][0]==1 && f.live[2][0][0]==2);
    check(f.storage.original(1)[0][0]==0);
  }
  {
    SparseShadowLocks locks;
    std::mutex meta;
    std::lock_guard<std::mutex> hold(meta);
    SparseShadowLocks::Lease lease(locks,meta,false,true,1,2);
    lease.capture([]{std::abort();});
  }
  std::puts("T1539_SPARSE_SHADOW_LOCKS_PASS cases=6");
}
