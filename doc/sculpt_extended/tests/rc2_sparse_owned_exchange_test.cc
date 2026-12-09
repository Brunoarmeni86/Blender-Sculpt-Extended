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
}
