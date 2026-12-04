/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_lifetime_witness.hh"
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>
#include <algorithm>
#include <vector>

using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
int main()
{
  int slot=0, other_slot=0;
  {
    LifetimeWitness w(false);
    BorrowedLifetime b;
    b.bind(&slot,&w);
    check(!b.matches(&slot) && b.generation()==0);
  }
  {
    LifetimeWitness w(true);
    BorrowedLifetime b;
    check(!b.matches(&slot));
    b.bind(&slot,&w);
    check(b.matches(&slot) && !b.matches(&other_slot) && b.same_instance(&slot,w));
    b.bind(nullptr,nullptr);
    check(!b.matches(nullptr) && !b.matches(&slot));
  }
  {
    BorrowedLifetime b;
    { LifetimeWitness w(true); b.bind(&slot,&w); check(b.matches(&slot)); }
    check(!b.matches(&slot));
  }
  {
    LifetimeWitness w(true);
    BorrowedLifetime b;
    b.bind(&slot,&w);
    auto observer=w.observe().lock();
    check(bool(observer));
    w.retire();
    check(!b.matches(&slot) && !observer->alive.load());
  }
  {
    // Reused address, distinct instance and control block.
    LifetimeWitness old(true), next(true);
    BorrowedLifetime b;
    b.bind(&slot,&old);
    const uint64_t old_gen=b.generation();
    check(old_gen!=0 && !b.same_instance(&slot,next));
    old.retire();
    check(!b.matches(&slot));
    b.bind(&slot,&next);
    check(b.matches(&slot) && b.same_instance(&slot,next));
    old.retire();
    check(b.matches(&slot) && b.generation()>old_gen);
  }
  {
    LifetimeWitness w(true);
    BorrowedLifetime b;
    b.bind(&slot,&w);
    auto observer=w.observe().lock();
    std::promise<void> retired;
    auto ready=retired.get_future();
    std::thread worker([&] { w.retire(); retired.set_value(); });
    ready.wait();
    check(!b.matches(&slot) && !observer->alive.load());
    worker.join();
  }
  {
    std::atomic<uint64_t> counter{std::numeric_limits<uint64_t>::max()-1};
    check(allocate_lifetime_generation(counter)==std::numeric_limits<uint64_t>::max()-1);
    check(allocate_lifetime_generation(counter)==0 && allocate_lifetime_generation(counter)==0);
  }
  {
    std::vector<uint64_t> ids(1024);
    std::vector<std::thread> threads;
    for (size_t lane=0; lane<8; ++lane) {
      threads.emplace_back([&,lane] {
        for (size_t i=lane; i<ids.size(); i+=8) {
          LifetimeWitness w(true);
          BorrowedLifetime b;
          b.bind(&slot,&w);
          ids[i]=b.generation();
        }
      });
    }
    for (auto &thread : threads) { thread.join(); }
    std::sort(ids.begin(),ids.end());
    check(ids.front()!=0 && std::adjacent_find(ids.begin(),ids.end())==ids.end());
  }
  std::puts("T1539_LIFETIME_WITNESS_PASS cases=8");
}
