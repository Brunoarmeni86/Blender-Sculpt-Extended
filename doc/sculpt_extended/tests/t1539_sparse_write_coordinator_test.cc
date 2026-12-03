/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_sparse_write_coordinator.hh"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>

using namespace blender::bke::multires_journal;
using P = PrewritePosition;
static constexpr Scope scope{1,2,3,7,128,2};
static void check(bool b) { if (!b) std::abort(); }
struct Fixture {
  SparseWriteCoordinator writer;
  P live[128][2]{};
  Fixture() { check(writer.try_arm_clean(scope)); }
  PrewriteDelta delta() {
    PrewriteDelta d;
    check(writer.try_compare(scope,[&](int g){return live[g];},[](int,int){},d));
    return d;
  }
  void add(int g) {
    check(writer.with_grid_write(scope,g,live[g],2,[](P *p,uint64_t){p[0][0]+=1;}));
  }
};
int main()
{
  {
    Fixture f;
    std::thread a([&]{for(int i=0;i<2000;++i) f.add(1);});
    std::thread b([&]{for(int i=0;i<2000;++i) f.add(1);});
    a.join(); b.join();
    check(f.live[1][0][0]==4000 && f.delta().changed_samples==1);
    check(f.writer.try_inspect([](const SparsePrewrite &s){
      check(s.captured_count()==1 && s.payload_bytes()==24 && s.original(1)[0][0]==0);
    }));
  }
  {
    Fixture f;
    /* Hold one mutation while another, disjoint shard, enters. Prove that
     * the global metadata mutex is not held across the mutation callback. */
    std::promise<void> entered, release, other;
    auto ready=entered.get_future(), proceed=release.get_future(), parallel=other.get_future();
    std::thread a([&]{
      check(f.writer.with_grid_write(scope,1,f.live[1],2,[&](P *p,uint64_t){
        entered.set_value(); proceed.wait(); p[0][0]=1;
      }));
    });
    ready.wait();
    std::thread b([&]{f.add(2);other.set_value();});
    check(parallel.wait_for(std::chrono::seconds(5))==std::future_status::ready);
    PrewriteDelta d;d.valid=true;
    check(!f.writer.try_compare(scope,[&](int g){return f.live[g];},[](int,int){},d));
    check(!d.valid && !f.writer.try_retire_after_verified_boundary());
    check(!f.writer.try_inspect([](const SparsePrewrite &){}));
    release.set_value();a.join();b.join();
    check(f.delta().changed_grids==2);
  }
  {
    Fixture f;
    auto pair=[&](int a,int b){
      check(f.writer.with_pair_write(scope,a,f.live[a],b,f.live[b],2,
        [](P *p,P *q,uint64_t){p[0][0]+=1;q[1][0]+=1;}));
    };
    std::thread a([&]{for(int i=0;i<1000;++i)pair(1,2);});
    std::thread b([&]{for(int i=0;i<1000;++i)pair(2,1);});
    a.join();b.join();
    check(f.live[1][0][0]==1000 && f.live[2][1][0]==1000);
    check(f.live[2][0][0]==1000 && f.live[1][1][0]==1000);
    check(f.delta().changed_samples==4);
  }
  {
    Fixture f;
    /* Distinct grids mapped to the same shard; same-grid pair too. */
    check(f.writer.with_pair_write(scope,1,f.live[1],65,f.live[65],2,
      [](P *p,P *q,uint64_t){p[0][0]=1;q[0][0]=2;}));
    check(f.writer.with_pair_write(scope,1,f.live[1],1,f.live[1],2,
      [](P *p,P *q,uint64_t){check(p==q);p[1][0]=3;}));
    check(f.delta().changed_samples==3);
  }
  {
    Fixture f;
    check(f.writer.try_retire_after_verified_boundary());
    Scope next=scope;++next.publication;
    check(f.writer.try_arm_clean(next,24));
    bool mutated=false;
    check(!f.writer.with_pair_write(next,1,f.live[1],2,f.live[2],2,
      [&](P *,P *,uint64_t){mutated=true;}));
    check(!mutated);
    check(f.writer.try_inspect([](const SparsePrewrite &s){
      check(s.failure()==PrewriteFailure::Budget && s.original(1)!=nullptr);
    }));
  }
  {
    Fixture f;
    f.add(1);
    f.writer.with_unknown_write([&]{f.live[2][0][0]=42;});
    check(!f.delta().valid);
    bool mutated=false;
    check(!f.writer.with_grid_write(scope,1,f.live[1],2,
      [&](P *,uint64_t){mutated=true;}));
    check(!mutated && f.live[2][0][0]==42);
    check(f.writer.try_inspect([](const SparsePrewrite &s){
      check(s.original(1)[0][0]==0 && s.failure()==PrewriteFailure::UnknownWriter);
    }));
  }
  {
    Fixture f;
    Scope stale=scope;++stale.view;
    bool mutated=false;
    check(!f.writer.with_grid_write(stale,1,f.live[1],2,
      [&](P *,uint64_t){mutated=true;}));
    check(!mutated && !f.delta().valid);
  }
  {
    Fixture f;
    bool mutated=false;
    check(!f.writer.with_pair_write(scope,1,f.live[1],2,f.live[1],2,
      [&](P *,P *,uint64_t){mutated=true;}));
    check(!mutated && !f.delta().valid);
  }
  {
    Fixture f;
    f.add(1);
    auto read=[&](int g){return f.live[g];};
    auto observe=[](int,int){};
    check(f.writer.try_commit_quiescent(scope,read,observe,
      [&](const SparsePrewrite &s,const PrewriteDelta &d){
        check(s.original(1)[0][0]==0 && d.changed_samples==1);
        return false;
      })==QuiescentCommit::Refused);
    check(f.writer.try_inspect([](const SparsePrewrite &s){
      check(s.state()==PrewriteState::Armed && s.original(1)[0][0]==0);
    }));
    f.add(1);
    check(f.writer.try_commit_quiescent(scope,read,observe,
      [&](const SparsePrewrite &,const PrewriteDelta &d){
        check(d.changed_samples==1 && f.live[1][0][0]==2);
        return true;
      })==QuiescentCommit::Committed);
    check(f.writer.try_inspect([](const SparsePrewrite &s){
      check(s.state()==PrewriteState::Idle && s.original(1)==nullptr);
    }));
  }
  {
    Fixture f;
    f.add(1);
    std::promise<void> entered,release,attempted;
    auto ready=entered.get_future(),proceed=release.get_future(),attempt=attempted.get_future();
    std::atomic<bool> mutated{false};
    std::thread publisher([&]{
      check(f.writer.try_commit_quiescent(scope,[&](int g){return f.live[g];},[](int,int){},
        [&](const SparsePrewrite &,const PrewriteDelta &d){
          check(d.changed_samples==1);
          entered.set_value();proceed.wait();
          check(!mutated.load() && f.live[2][0][0]==0);
          return true;
        })==QuiescentCommit::Committed);
    });
    ready.wait();
    std::thread worker([&]{
      attempted.set_value();
      check(!f.writer.with_grid_write(scope,2,f.live[2],2,
        [&](P *,uint64_t){mutated.store(true);}));
    });
    attempt.wait();
    check(!f.writer.try_retire_after_verified_boundary());
    release.set_value();publisher.join();worker.join();
    check(!mutated.load());
  }
  {
    Fixture f;
    f.writer.with_unknown_write([&]{f.live[2][0][0]=42;});
    bool published=false;
    check(f.writer.try_commit_quiescent(scope,[&](int g){return f.live[g];},[](int,int){},
      [&](const SparsePrewrite &,const PrewriteDelta &){published=true;return true;})==
      QuiescentCommit::Invalid);
    check(!published);
  }
  std::puts("T1539_SPARSE_WRITE_COORDINATOR_PASS cases=11");
}
