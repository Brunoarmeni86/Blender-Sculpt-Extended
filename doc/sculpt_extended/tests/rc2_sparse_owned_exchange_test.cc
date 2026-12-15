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
    check(!s.reserve(SIZE_MAX) && s.size() == 0 && first == a && !second,
          "unrepresentable bookkeeping capacity leaves slots untouched");
    check(s.reserve(2), "reserve bookkeeping before adoption");
    Swap::Pointer replacement(new int(10)), materialized(new int(20));
    int *b=replacement.get(), *c=materialized.get();
    check(s.add(11,first,replacement) && !replacement && s.add(22,second,materialized) &&
          !materialized && s.size()==2, "adopt two owned alternatives");
    Swap::Pointer duplicate(new int(30));
    check(!s.add(first,duplicate) && duplicate, "duplicate slot refused without adoption");
    check(s.seal() && s.ready(), "seal exact slots");
    check(!s.reserve(3) && s.ready(), "sealed binding rejects capacity changes");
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
  /* Nonallocating recovery-owner handoff keeps the alternates alive
   * after the operation object dies. It never silently moves a binding. */
  {
    int *slot=new int(1), *original=slot;
    const int initial_releases=released;
    {
      Swap escrow;
      {
        Swap operation;
        Swap::Pointer proposal(new int(10));
        check(operation.add(41,slot,proposal), "escrow adopts candidate");
        check(!operation.transfer_unbound_to(escrow), "unsealed escrow handoff refused");
        check(operation.seal() && !operation.transfer_unbound_to(escrow),
              "bound escrow handoff refused");
        operation.exchange_unchecked();
        operation.release_binding();
        check(!operation.transfer_unbound_to(operation), "self handoff refused");
        Swap occupied;
        int *other=new int(2);
        Swap::Pointer other_candidate(new int(3));
        check(occupied.add(42,other,other_candidate) && occupied.seal(),
              "occupied recovery target");
        occupied.release_binding();
        check(!operation.transfer_unbound_to(occupied) && operation.size()==1 &&
              occupied.size()==1 && *slot==10, "occupied handoff leaves both owners intact");
        Release{}(other);
        check(operation.transfer_unbound_to(escrow) && operation.size()==0 &&
              escrow.size()==1 && !escrow.ready(), "handoff moves alternate without a live binding");
      }
      check(released==initial_releases+2 && *slot==10 && escrow.size()==1,
            "original alternate survives destruction of operation");
      check(!escrow.rebind([](uint64_t)->int ** {return nullptr;}),
            "unknown recovery owner still refuses");
      check(escrow.rebind([&](uint64_t key)->int ** {return key==41?&slot:nullptr;}),
            "independently resolved recovery owner");
      escrow.exchange_unchecked();
      check(slot==original && *slot==1 && released==initial_releases+2,
            "exact reverse after recovery handoff");
      escrow.release_binding();
    }
    check(released==initial_releases+3 && slot==original,
          "recovery owner frees proposal exactly once");
    Release{}(slot);
  }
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

  /* The forward plan may fit its revision budget while its inverse does
   * not. Reserve capacity for BOTH directions before the first store. */
  {
    constexpr auto mask=bit(Channel::Positions);
    Revisions initial;
    initial.channel[size_t(Channel::Positions)]=std::numeric_limits<uint64_t>::max()-1;
    auto first=initial;
    check(first.notify(mask),"one remaining revision");
    auto second=first;
    check(!second.notify(mask) && second.exhausted &&
          initial.channel[size_t(Channel::Positions)]==std::numeric_limits<uint64_t>::max()-1,
          "reject forward-only capacity before install");
  }
  /* Model the same paired ChannelPlans with actual owned allocations.
   * The verifier can fail or throw, but the reverse plan has already
   * been sealed and its revision capacity checked. */
  for (int fault=0;fault<3;++fault) {
    constexpr auto mask=bit(Channel::Positions);
    int *slot=new int(1),*old=slot;
    {
      Swap swap;
      Swap::Pointer next(new int(10));
      int *proposed=next.get();
      check(swap.add(31,slot,next) && swap.seal(),"pair binds owned slot");
      Revisions revision,forward_revision=revision;
      check(forward_revision.notify(mask),"forward capacity");
      Revisions restored_revision=forward_revision;
      check(restored_revision.notify(mask),"reverse capacity");
      ChannelPlan forward(32,1,revision,mask,all_channels),
                  reverse(32,1,forward_revision,mask,all_channels);
      const auto charge=[&](ChannelPlan &p,const Revisions &r) {
        return p.reserve(Channel::Positions,2,sizeof(int)) &&
               p.prepared(Channel::Positions,swap.ready()) && p.seal(1,r,swap.ready());
      };
      check(charge(forward,revision) && charge(reverse,forward_revision),"seal pair before stores");
      auto mismatched_revision = forward_revision;
      check(mismatched_revision.notify(bit(Channel::Masks)), "build stale reverse revision");
      ChannelPlan stale_reverse(32, 1, mismatched_revision, mask, all_channels);
      check(charge(stale_reverse, mismatched_revision), "seal incompatible inverse");
      const auto ready = [&]() noexcept { return swap.ready(); };
      const auto exchange = [&]() noexcept { swap.exchange_unchecked(); };
      const auto verify = [&]() {
        check(slot == proposed && *slot == 10, "pair installs actual candidate");
        if (fault == 2) throw 1;
        return fault == 0;
      };
      check(verify_and_restore(forward, stale_reverse, 1, revision, ready,
                               exchange, verify, exchange) == PairedExchangeResult::Refused &&
                slot == old && revision.channel[size_t(Channel::Positions)] == 0,
            "stale inverse refuses before any store");
      const auto result = verify_and_restore(forward, reverse, 1, revision, ready,
                                             exchange, verify, exchange);
      check(slot == old && *slot == 1 && revision.channel == restored_revision.channel,
            "pair restores regardless of verifier");
      check(result == (fault == 0 ? PairedExchangeResult::VerifiedAndRestored :
                                   PairedExchangeResult::FailedAndRestored),
            "pair distinguishes verifier outcome");
      for (size_t j=0;j<channel_count;++j)
        check(revision.channel[j]==(j==size_t(Channel::Positions)?2u:0u),"pair protected revisions");
    }
    Release{}(slot);
  }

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
  for (int stop = 1; stop <= 3; ++stop) {
    /* Exercise the same reversal with owned slots, including implicit
     * High and Low payloads and an Axis payload removed by the proposal. */
    int *high = nullptr;
    int *axis = new int(2);
    int *low = nullptr;
    int *original_axis = axis;
    const int initial_releases = released;
    {
      Swap high_exchange, axis_exchange, low_exchange;
      Swap::Pointer next_high(new int(10)), next_axis, next_low(new int(30));
      check(high_exchange.add(high, next_high) && high_exchange.seal() &&
                axis_exchange.add(axis, next_axis) && axis_exchange.seal() &&
                low_exchange.add(low, next_low) && low_exchange.seal(),
            "seal real owned High Axis Low slots");
      bool admitted = false;
      int stores = 0;
      const auto ready = [&]() noexcept {
        return admitted && high_exchange.ready() && axis_exchange.ready() && low_exchange.ready();
      };
      const auto step = [&](int group) noexcept {
        ++stores;
        if (group == 1) high_exchange.exchange_unchecked();
        if (group == 2) axis_exchange.exchange_unchecked();
        if (group == 3) low_exchange.exchange_unchecked();
      };
      const auto fail_after_stores = [&]() -> bool {
        check(high && *high == 10 && (stop >= 2 ? !axis : axis == original_axis) &&
                  (stop == 3 ? low && *low == 30 : !low) && released == initial_releases,
              "prefix owns the expected materialized and implicit payloads");
        throw 1;
      };
      check(rehearse_steps(stop, ready, step, fail_after_stores) == RehearsalResult::Refused &&
                stores == 0 && !high && axis == original_axis && !low,
            "refused admission leaves all owned slots untouched");
      admitted = true;
      check(rehearse_steps(stop, ready, step, fail_after_stores) == RehearsalResult::RolledBack &&
                stores == 2 * stop && !high && axis == original_axis && *axis == 2 && !low &&
                released == initial_releases,
            "rollback restores owned allocation identities before cleanup");
      high_exchange.release_binding();
      axis_exchange.release_binding();
      low_exchange.release_binding();
      const auto resolve_high = [&](uint64_t) { return &high; };
      const auto resolve_axis = [&](uint64_t) { return &axis; };
      const auto resolve_low = [&](uint64_t) { return &low; };
      check(!rebind_owned_exchange_groups(high_exchange, axis_exchange, low_exchange,
                                          resolve_high, resolve_axis,
                                          [](uint64_t) -> int ** { return nullptr; }) &&
                !high_exchange.ready() && !axis_exchange.ready() && !low_exchange.ready(),
            "late Low refusal clears earlier High and Axis bindings");
      check(rebind_owned_exchange_groups(high_exchange, axis_exchange, low_exchange,
                                         resolve_high, resolve_axis, resolve_low) &&
                !high && axis == original_axis && !low && released == initial_releases,
            "retry binds all groups without touching payloads");
    }
    check(released == initial_releases + 2 && axis == original_axis && *axis == 2,
          "escrow frees only proposal allocations");
    Release{}(axis);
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
