/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_mutation_batch.hh"
#include "BKE_multires_xperf_normal_cache.hh"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <stdexcept>
#include <thread>
#include <type_traits>

using namespace blender::bke::multires_journal;
using Gate = MutationBatchGate;
using Binding = MutationBinding;
static constexpr Binding initial{1, 11, 12, 13, 14};
static void check(bool b) { if (!b) std::abort(); }
static void bind(Gate &g)
{
  auto e = g.try_exclusive({});
  check(bool(e) && e.rebind(initial));
}
int main()
{
  static_assert(!std::is_copy_constructible_v<Gate::Exclusive>);
  static_assert(std::is_copy_constructible_v<Gate::Batch>);
  static_assert(std::is_copy_constructible_v<Gate::Read>);
  {
    Gate previous, current;
    bind(previous);
    bind(current);
    auto exclusive = previous.try_exclusive(initial);
    auto next = current.try_exclusive(initial);
    check(previous.owns_exclusive(exclusive, initial));
    check(current.owns_exclusive(next, initial));
    exclusive = std::move(next);
    check(!next && current.owns_exclusive(exclusive, initial));
    check(bool(previous.try_read(initial)) && !current.try_read(initial));
    exclusive = {};
    check(bool(current.try_read(initial)));
  }
  {
    Gate::Exclusive exclusive;
    {
      Gate retired;
      bind(retired);
      exclusive = retired.try_exclusive(initial);
      check(retired.owns_exclusive(exclusive, initial));
    }
    check(bool(exclusive));
    exclusive = {};
  }
  {
    Gate g;
    check(!g.try_begin({}) && !g.try_begin(initial));
    bind(g);
    check(bool(g.try_begin(initial)) && !g.try_exclusive({}));
  }
  {
    Gate g; bind(g);
    auto batch = g.try_begin(initial);
    check(batch.matches(initial));
    check(!g.try_exclusive(initial) && !g.try_begin(initial));
    batch = {};
    check(bool(g.try_exclusive(initial)));
  }
  {
    Gate g; bind(g);
    auto root = g.try_begin(initial);
    auto worker = root;
    root = {};
    check(worker.matches(initial) && !g.try_exclusive(initial));
    worker = {};
    check(bool(g.try_exclusive(initial)));
  }
  {
    Gate g; bind(g);
    auto root = g.try_begin(initial);
    std::promise<void> wrote, resume, journal;
    auto ready = wrote.get_future(), proceed = resume.get_future(), merged = journal.get_future();
    std::atomic<int> stage{0};
    std::thread worker([token=root, &wrote, &proceed, &journal, &stage] {
      check(token.matches(initial));
      stage = 1; wrote.set_value();
      proceed.wait();
      stage = 2; journal.set_value();
    });
    check(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    check(stage == 1 && !g.try_exclusive(initial));
    resume.set_value();
    check(merged.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    worker.join();
    // Journal merged, PBVH/bounds not yet tagged: outer reservation still active.
    check(stage == 2 && !g.try_exclusive(initial));
    stage = 3; root = {};
    check(stage == 3 && bool(g.try_exclusive(initial)));
  }
  {
    Gate g; bind(g);
    auto root = g.try_begin(initial);
    std::promise<void> a, b, resume;
    auto ar=a.get_future(), br=b.get_future();
    auto go=resume.get_future().share();
    std::thread x([token=root,&a,go]{check(token.matches(initial));a.set_value();go.wait();});
    std::thread y([token=root,&b,go]{check(token.matches(initial));b.set_value();go.wait();});
    check(ar.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    check(br.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    check(!g.try_exclusive(initial));
    resume.set_value();x.join();y.join();
    check(!g.try_exclusive(initial));
  }
  {
    Gate g; bind(g);
    auto e = g.try_exclusive(initial);
    check(bool(e) && !g.try_begin(initial) && !g.try_exclusive(initial));
    Binding next=initial; ++next.generation; ++next.storage;
    check(!e.rebind(initial) && e.rebind(next));
    check(!g.try_begin(next));
    e = {};
    check(!g.try_begin(initial) && bool(g.try_begin(next)));
  }
  {
    Gate g; bind(g);
    Binding stale=initial; ++stale.view;
    check(!g.try_begin(stale) && !g.try_exclusive(stale));
    auto e=g.try_exclusive(initial);
    Binding bad=initial; ++bad.generation; bad.owner=0;
    check(!e.rebind(bad));
    e={}; check(bool(g.try_begin(initial)));
  }
  {
    Gate g; bind(g);
    try {
      auto token=g.try_begin(initial);
      check(bool(token)); throw std::runtime_error("injected");
    } catch (const std::runtime_error &) {}
    check(bool(g.try_exclusive(initial)));
  }
  {
    Gate g; bind(g);
    try {
      auto e=g.try_exclusive(initial);
      check(bool(e)); throw std::runtime_error("refusal");
    } catch (const std::runtime_error &) {}
    check(bool(g.try_begin(initial)));
  }
  {
    Gate::Batch token;
    { Gate g; bind(g); token=g.try_begin(initial); }
    // Only the gate control block survives, not a native owner or data buffer.
    check(token.matches(initial));
    token={};
  }
  {
    Gate g;
    auto token = g.try_begin_unbound_probe();
    check(bool(token) && !token.matches({}) && !token.matches(initial));
    check(!g.try_exclusive({}) && !g.try_begin_unbound_probe());
    token = {};
    auto exclusive = g.try_exclusive({});
    check(bool(exclusive) && !g.try_begin_unbound_probe());
    check(exclusive.rebind(initial));
    exclusive = {};
    check(!g.try_begin_unbound_probe() && bool(g.try_begin(initial)));
  }
  {
    UnboundNativeBoundary disabled(nullptr);
    Gate g;
    check(bool(disabled) && !disabled.owns_unbound(g));
  }
  {
    Gate g;
    check(g.idle());
    auto batch = g.try_begin_unbound_probe();
    check(!g.idle());
    UnboundNativeBoundary denied(&g);
    check(!denied && bool(batch));
    batch = {};
    UnboundNativeBoundary admitted(&g);
    Gate other;
    UnboundNativeBoundary other_boundary(&other);
    check(!g.idle() && bool(admitted) && admitted.owns_unbound(g) &&
          !admitted.owns_unbound(other) && other_boundary.owns_unbound(other));
    check(!denied.owns_unbound(g));
  }
  {
    auto retired=std::make_unique<Gate>();
    UnboundNativeBoundary old(retired.get());
    check(old.owns_unbound(*retired));
    retired.reset();
    Gate replacement;
    UnboundNativeBoundary fresh(&replacement);
    check(bool(old) && bool(fresh) && !old.owns_unbound(replacement) &&
          fresh.owns_unbound(replacement));
  }
  {
    Gate g;
    bool published = false, retired = false;
    {
      UnboundNativeBoundary outer(&g);
      check(bool(outer));
      // Model inner flush and a later retirement under the SAME boundary.
      const auto inner = [&] {
        check(!g.try_begin_unbound_probe());
        published = true;
      };
      inner();
      check(published && !retired && !g.try_begin_unbound_probe());
      UnboundNativeBoundary recursive(&g);
      check(!recursive);
      retired = true;
    }
    check(published && retired && bool(g.try_begin_unbound_probe()));
  }
  {
    Gate g;
    const auto rejected_flush = [&] {
      UnboundNativeBoundary boundary(&g);
      check(bool(boundary));
      return false;
    };
    check(!rejected_flush() && bool(g.try_begin_unbound_probe()));
  }
  {
    Gate g;
    auto batch = g.try_begin_unbound_probe();
    int edits=0;
    const auto structural = [&](bool flush_ok, bool valid) {
      UnboundNativeBoundary boundary(&g);
      if (!boundary || !flush_ok || !valid) {
        return false;
      }
      // Model retire -> layer mutation -> storage mutation without re-entry.
      for (int i=0; i<3; ++i) {
        check(!g.try_begin_unbound_probe());
        ++edits;
      }
      return true;
    };
    check(!structural(true,true) && edits==0);
    batch={};
    check(!structural(false,true) && edits==0);
    check(!structural(true,false) && edits==0);
    check(structural(true,true) && edits==3 && bool(g.try_begin_unbound_probe()));
  }
  {
    Gate g;
    check(!g.batch_active());
    auto token = g.try_begin_unbound_probe();
    check(g.batch_active());
    auto worker = token;
    token = {};
    check(g.batch_active());
    worker = {};
    check(!g.batch_active());
    UnboundNativeBoundary boundary(&g);
    check(bool(boundary) && !g.batch_active() && g.exclusive_active());
  }
  /* F22-H1: bound read group excludes mutation and replacement through
   * worker completion; invalid/unbound/stale identities never admit. */
  {
    Gate g;
    check(!g.try_read({}) && !g.try_read(initial));
    bind(g);
    Binding stale = initial; ++stale.storage;
    check(!g.try_read(stale));
    auto reader = g.try_read(initial);
    check(reader.matches(initial) && !reader.matches(stale));
    check(!g.batch_active() && !g.exclusive_active());
    check(!g.try_begin(initial) && !g.try_exclusive(initial) && !g.try_read(initial));
    std::promise<void> entered, resume;
    auto ready = entered.get_future(), proceed = resume.get_future();
    std::thread worker([token=reader,&entered,&proceed] {
      check(token.matches(initial));
      entered.set_value();
      proceed.wait();
    });
    check(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    reader = {};
    check(!g.try_begin(initial) && !g.try_exclusive(initial));
    resume.set_value();
    worker.join();
    auto write = g.try_begin(initial);
    check(bool(write) && !g.try_read(initial));
    write = {};
    auto exclusive = g.try_exclusive(initial);
    check(bool(exclusive) && !g.try_read(initial));
    Binding next = initial; ++next.generation; ++next.storage;
    check(exclusive.rebind(next));
    exclusive = {};
    check(!g.try_read(initial) && bool(g.try_read(next)));
  }
  /* F22-H2/H4/H5: same numeric IDs on a foreign gate do not authorize
   * reads or invalidation. Dirty revisions cannot accept stale fills. */
  {
    using namespace blender::bke::xperf;
    Gate g, foreign; bind(g); bind(foreign);
    BoundNormalRevisionCache cache(g);
    NormalTileBits a{}, b{}, out{};
    a[0] = {1,2,3}; b[0] = {4,5,6};
    const NormalTileKey dirty{0,1,2,2}, clean{1,1,2,2};
    constexpr uint64_t producer = 27;
    int w = 0, h = 0;
    uint64_t revision = 0;
    auto wrong = foreign.try_exclusive(initial);
    check(!cache.bind(wrong,initial,producer,3,33,16,1000000));
    auto e = g.try_exclusive(initial);
    check(cache.bind(e,initial,producer,3,33,16,1000000));
    check(cache.put(e,initial,producer,dirty,16,16,a));
    check(cache.put(e,initial,producer,clean,16,16,b));
    const uint64_t changed[] = {0};
    check(!cache.before_write(wrong,initial,producer,changed,1,true,revision) && !revision);
    e = {}; wrong = {};
    auto reader = g.try_read(initial);
    auto impostor = foreign.try_read(initial);
    check(!cache.get(impostor,initial,producer,dirty,w,h,out));
    check(!cache.get(reader,initial,producer+1,dirty,w,h,out));
    check(cache.get(reader,initial,producer,dirty,w,h,out) && out == a);
    check(!g.try_exclusive(initial));
    reader = {}; impostor = {};
    e = g.try_exclusive(initial);
    check(cache.before_write(e,initial,producer,changed,1,true,revision) && revision == 2);
    check(!cache.put(e,initial,producer,dirty,16,16,a));
    check(cache.put(e,initial,producer,{0,revision,2,2},16,16,b));
    e = {};
    reader = g.try_read(initial);
    check(!cache.get(reader,initial,producer,dirty,w,h,out));
    check(cache.get(reader,initial,producer,clean,w,h,out) && out == b);
    check(cache.get(reader,initial,producer,{0,revision,2,2},w,h,out) && out == b);
    reader = {};
    e = g.try_exclusive(initial);
    check(!cache.before_write(e,initial,producer,nullptr,0,false,revision) && !revision);
    e = {};
    reader = g.try_read(initial);
    check(!cache.get(reader,initial,producer,clean,w,h,out));
  }
  {
    using namespace blender::bke::xperf;
    Gate g; bind(g);
    BoundNormalRevisionCache cache(g);
    auto e = g.try_exclusive(initial);
    check(cache.bind(e,initial,27,2,33,16,1000000));
    NormalTileBits data{}, out{};
    const NormalTileKey key{0,1,2,2};
    check(cache.put(e,initial,27,key,16,16,data));
    Binding next = initial; ++next.generation; ++next.storage;
    check(e.rebind(next));
    check(!cache.put(e,initial,27,key,16,16,data));
    check(!cache.put(e,next,27,key,16,16,data));
    e = {};
    auto reader = g.try_read(next);
    int w = 0, h = 0;
    check(!cache.get(reader,next,27,key,w,h,out));
    reader = {};
    e = g.try_exclusive(next);
    check(cache.retire(e,next));
    check(!cache.bind(e,next,27,2,33,16,1000000));
  }
  if (std::getenv("BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539")) {
    for (const char *stage : {"BEFORE_RESTORE", "BEFORE_DIRTY_TAG", "AFTER_DIRTY_TAG"}) {
      native_batch_record("FLUSH_BUSY", true);
      std::puts("UNRELATED STDOUT");
      native_batch_record(stage, true);
    }
  }
  std::puts("T1539_MUTATION_BATCH_PASS cases=22");
}
