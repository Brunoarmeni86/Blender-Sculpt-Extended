/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_sparse_owned_exchange.hh"
#include "BKE_multires_transaction.hh"
#include <cstdlib>
#include <iostream>

using namespace blender::bke::multires_transaction;
using namespace blender::bke::multires_changes;
static int released=0;
struct Release { void operator()(int *p) const noexcept { ++released; delete p; } };
using Swap=SparseOwnedExchange<int, Release>;
static void check(bool ok, const char *label)
{
  if (!ok) { std::cerr << "FAIL " << label << '\n'; std::exit(1); }
  std::cout << "PASS " << label << '\n';
}
int main()
{
  int *first=new int(1), *second=nullptr;
  int *a=first;
  {
    Swap s;
    Swap::Pointer replacement(new int(10)), materialized(new int(20));
    int *b=replacement.get(), *c=materialized.get();
    check(s.add(11,first,replacement) && !replacement && s.add(22,second,materialized) &&
          !materialized && s.size()==2, "adopt two owned alternatives");
    Swap::Pointer duplicate(new int(30));
    check(!s.add(first,duplicate) && duplicate, "duplicate slot refused without adoption");
    check(s.seal() && s.ready(), "seal exact slots");
    Revisions revisions;
    constexpr auto mask=bit(Channel::Positions);
    ChannelPlan abort(128,1,revisions,mask,mask);
    check(abort.reserve(Channel::Positions,2,sizeof(int)) &&
          abort.prepared(Channel::Positions,true) && abort.seal(1,revisions,s.ready()) &&
          abort.abort() && !abort.publish(1,revisions,[&]() noexcept {s.exchange_unchecked();}) &&
          first==a && second==nullptr, "abort without ownership change");
    const auto publish=[&]() {
      ChannelPlan plan(128,1,revisions,mask,mask);
      return plan.reserve(Channel::Positions,2,sizeof(int)) &&
             plan.prepared(Channel::Positions,true) && plan.seal(1,revisions,s.ready()) &&
             plan.publish(1,revisions,[&]() noexcept {s.exchange_unchecked();});
    };
    check(publish() && first==b && second==c && *first==10 && *second==20 &&
          released==0, "forward transfers ownership");
    int outsider=9;
    first=&outsider;
    check(!s.ready() && !publish() && first==&outsider, "stale target refuses publication");
    first=b;
    s.release_binding();
    check(!s.ready() && !publish(), "retired slots cannot publish");
    int *relocated_first=first, *relocated_second=second;
    first=nullptr; second=nullptr;
    check(!s.rebind([&](uint64_t key) -> int ** {
      return key==11 ? &relocated_first : nullptr;
    }) && !s.ready(), "partial rebind refuses all slots");
    check(!s.rebind([&](uint64_t) { return &relocated_first; }) && !s.ready(),
          "aliased destination refused");
    check(!s.rebind([&](uint64_t key) -> int ** {
      if (key==11) return &relocated_first;
      relocated_first=&outsider;
      return &relocated_second;
    }) && !s.ready(), "late resolver invalidation rejects entire binding");
    relocated_first=b;
    check(s.rebind([&](uint64_t key) -> int ** {
      return key==11 ? &relocated_first : key==22 ? &relocated_second : nullptr;
    }) && s.ready(), "resolve fresh directory by stable keys");
    check(publish() && relocated_first==a && !relocated_second &&
          *relocated_first==1 && released==0,
          "undo restores implicit and materialized pages");
    s.release_binding();
    first=relocated_first; second=relocated_second;
    relocated_first=nullptr; relocated_second=nullptr;
    check(s.rebind([&](uint64_t key) -> int ** {
      return key==11 ? &first : key==22 ? &second : nullptr;
    }) && s.ready(), "rebind again before redo");
    check(publish() && first==b && second==c && released==0, "redo transfers same pages");
  }
  check(released==2 && *first==10 && *second==20,
        "destroy snapshot frees old page and rejected candidate only");
  Release{}(first); Release{}(second);
  check(released==4,"installed owner frees remaining pages exactly once");
  /* Match the native Grid = float[3] allocation type, rather than only
   * testing a scalar. Its deleter must free the whole page allocation. */
  using Grid = float[3];
  struct GridRelease {
    void operator()(Grid *p) const noexcept { delete[] p; }
  };
  using GridSwap = SparseOwnedExchange<Grid, GridRelease>;
  Grid *page = new Grid[2]{{1.0f,2.0f,3.0f},{4.0f,5.0f,6.0f}};
  {
    GridSwap swap;
    GridSwap::Pointer next(new Grid[2]{{7.0f,8.0f,9.0f},{10.0f,11.0f,12.0f}});
    check(swap.add(31,page,next) && swap.seal() && swap.ready(),
          "native-shaped page allocation adopted");
    swap.exchange_unchecked();
    check(page[1][2]==12.0f, "native-shaped page forward");
    swap.release_binding();
    check(swap.rebind([&](uint64_t key) -> Grid ** {return key==31 ? &page : nullptr;}),
          "native-shaped page rebind");
    swap.exchange_unchecked();
    check(page[0][0]==1.0f && page[1][2]==6.0f, "native-shaped page reverse");
  }
  delete[] page;

  /* High, Axis and Low groups can have different allocations and count
   * fields. The shared rehearsal must reverse in exact inverse order,
   * even when a verifier throws after all stores. */
  for (int stop=1;stop<=3;++stop) {
    int a[3]={1,2,3}, b[3]={10,20,30};
    int order[6]={}, n=0;
    const auto ready=[]() noexcept { return true; };
    const auto step=[&](int i) noexcept {
      order[n++]=i;
      std::swap(a[i-1],b[i-1]);
    };
    const auto result=rehearse_steps(stop,ready,step,[&]() -> bool {
      for (int i=0;i<stop;++i) check(a[i]==10*(i+1),"forward installed prefix");
      throw 1;
    });
    check(result==RehearsalResult::RolledBack && n==2*stop &&
          a[0]==1 && a[1]==2 && a[2]==3,"throw restores all groups");
    for (int i=0;i<stop;++i)
      check(order[i]==i+1 && order[stop+i]==stop-i,"reverse group order");
  }
  {
    int slot=1, stores=0;
    bool bound=true;
    const auto ready=[&]() noexcept { return bound; };
    const auto step=[&](int) noexcept { slot=11-slot; ++stores; };
    check(rehearse_steps(1,ready,step,[&]{return false;})==RehearsalResult::RolledBack &&
          slot==1 && stores==2,"failed verifier restores");
    check(rehearse_steps(1,ready,step,[&]{return true;})==RehearsalResult::Verified &&
          slot==1 && stores==4,"verified rehearsal still restores");
    bound=false;
    check(rehearse_steps(1,ready,step,[&]{return true;})==RehearsalResult::Refused &&
          slot==1 && stores==4,"stale admission never stores");
    bound=true;
    check(rehearse_steps(1,ready,step,[&]{bound=false;return false;})==RehearsalResult::Fatal &&
          slot==10 && stores==5,"lost binding forbids unsafe reverse");
  }
}
