/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_tangent_low_stable01.hh"
#include "BKE_multires_carry_transfer_stable01.hh"
#include "BKE_multires_reader_census_stable01.hh"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <future>
using namespace blender::bke::multires_layer_residual;
static void check(bool ok, const char *label)
{
  if (!ok) { std::cerr << "FAIL " << label << '\n'; std::exit(1); }
  std::cout << "PASS " << label << '\n';
}
static void transfer_contract()
{
  namespace wire=blender::bke::multires_layer_residual::carry_transfer;
  wire::Packet p;
  p.modifier_uid=3; p.layer_uid=7; p.level=4; p.strength_bits=0xbf000000;
  p.corners={22,11};
  p.target.resize(162);
  wire::Page page;
  page.corner=11; page.old_high.resize(81); page.next_high.resize(81);
  page.old_high[10]={0,0,0x3d000000}; page.next_high[10]={0,0,0x3d000001};
  p.pages.push_back(page);
  wire::Page implicit;
  implicit.corner=22; implicit.next_high.resize(81);
  implicit.next_high[11]={0,0,0x80000000};
  p.pages.push_back(implicit);
  p.before.axis.push_back({7,11,4,10,page.old_high[10],0x3c800000});
  p.after.axis.push_back({7,11,4,10,page.next_high[10],0x3c800000});
  p.after.low.push_back({7,22,4,11,implicit.next_high[11],{0,0,0x3c000000}});
  p.target[91]={0,0,0x80000000};
  std::vector<uint32_t> words,roundtrip;
  wire::Packet decoded;
  check(wire::encode(p,words) && wire::decode(words,decoded) &&
        wire::encode(decoded,roundtrip) && roundtrip==words &&
        decoded.pages[1].old_high.empty() && decoded.corners==p.corners &&
        decoded.target[91]==p.target[91] &&
        decoded.strength_bits==p.strength_bits, "D4 carry packet roundtrip exact bits");
  for (size_t n=0;n<words.size();++n) {
    std::vector<uint32_t> cut(words.begin(),words.begin()+n);
    if (wire::decode(cut,decoded)) check(false,"D4 truncated packet accepted");
  }
  check(wire::encode(decoded,roundtrip) && roundtrip==words,
        "D4 all truncated packets rejected without replacing output");
  auto bad_words=words; bad_words.push_back(0);
  check(!wire::decode(bad_words,decoded),"D4 trailing words rejected");
  bad_words=words; bad_words[1]=2;
  check(!wire::decode(bad_words,decoded),"D4 unknown version refused");
  bad_words=words; bad_words[6]=0xffffffffu;
  check(!wire::decode(bad_words,decoded),"D4 oversized corner extent refused");
  auto bad=p; bad.corners[0]=11;
  check(!wire::encode(bad,roundtrip) && roundtrip==words,"D4 duplicate ordered corner ID refused");
  bad=p; bad.pages[1].corner=11;
  check(!wire::encode(bad,roundtrip),"D4 duplicate page refused");
  bad=p; bad.after.low[0].expected_high[2]=0;
  check(!wire::encode(bad,roundtrip),"D4 stale High including signed zero refused");
  bad=p; bad.before.low.push_back(p.after.low[0]);
  check(!wire::encode(bad,roundtrip),"D4 implicit High cannot bind old Low");
  bad=p; bad.target[0][0]=0x7f800000;
  check(!wire::encode(bad,roundtrip),"D4 nonfinite target refused");
  bad=p; bad.pages[0].next_high.pop_back();
  check(!wire::encode(bad,roundtrip),"D4 incomplete page refused");
  bad=p; bad.after={};
  check(wire::encode(bad,roundtrip) && wire::decode(roundtrip,decoded) &&
        decoded.after.axis.empty() && decoded.after.low.empty(),"D4 explicit removal preserved");
}

static void reader_census_contract()
{
  using blender::bke::multires_journal::ReaderCensus;
  ReaderCensus census;
  const auto original=census.add({{11,22,33,33,0},true});
  const auto alias=census.add({{77,22},true});
  const auto unrelated=census.add({{99},true});
  auto r=census.inspect(original,{{22,11},true});
  check(original && alias && unrelated && original!=alias && r.valid && r.complete &&
        r.self && r.self_matches && r.readers==3 && !r.sole_generation &&
        r.matches==std::vector<uint64_t>{original,alias},
        "D4 live reader address alias census");
  check(census.update(alias,{{77,88},true}),"D4 update descriptor dependencies");
  r=census.inspect(original,{{22},true});
  check(r.complete && r.matches==std::vector<uint64_t>{original},"D4 retired alias after rebind");
  census.remove(original);
  r=census.inspect(original,{{22},true});
  check(!r.self && !r.self_matches && r.matches.empty(),"D4 retired generation absent");
  const auto reused=census.add({{22},true});
  r=census.inspect(original,{{22},true});
  check(reused!=original && !r.self && r.matches==std::vector<uint64_t>{reused},
        "D4 reused address never reuses generation");
  check(census.update(alias,{{77},false}),"D4 incomplete reader recorded");
  check(!census.inspect(reused,{{22},true}).complete,"D4 incomplete reader cannot certify census");
  census.remove(alias);
  check(census.inspect(reused,{{22},true}).complete,"D4 incomplete reader retired");
  check(!census.update(original,{{22},true}),"D4 stale update refused");
  check(!census.inspect(reused,{{22},true}).complete,"D4 bookkeeping failure sticky");
  census.remove(reused); census.remove(unrelated);
  r=census.inspect(0,{{22},true});
  check(r.readers==0 && !r.sole_generation,"D4 all registered readers retired");

  ReaderCensus interrupted_rebuild;
  const auto detached = interrupted_rebuild.add({{77},true});
  r=interrupted_rebuild.inspect(0,{{22},true});
  check(r.complete && !r.self && r.matches.empty() && r.sole_generation==detached,
        "D4 interrupted rebuild identifies the sole disjoint evaluator without a view");
  check(interrupted_rebuild.update(detached,{{22},true}),"D4 update interrupted dependency");
  r=interrupted_rebuild.inspect(0,{{22},true});
  check(r.sole_generation==detached && r.matches==std::vector<uint64_t>{detached},
        "D4 interrupted rebuild detects an evaluator still borrowing the master");

  ReaderCensus publication;
  const auto disjoint = publication.add({{77},true});
  bool stored = false;
  const auto store = [&]() noexcept { stored = true; return true; };
  check(!publication.store_if_disjoint({{77},true}, disjoint, store) && !stored,
        "overlapping evaluator refuses the store callback");
  check(!publication.store_if_disjoint({{22},true}, unrelated, store) && !stored,
        "stale evaluator generation refuses the store callback");

  std::promise<void> attempt;
  std::promise<void> begin_read;
  auto attempting = attempt.get_future();
  auto begin = begin_read.get_future();
  auto reader = std::async(std::launch::async, [&] {
    begin.wait();
    attempt.set_value();
    auto binding = publication.lock_binding();
    /* A nested registration uses the same boundary as preparation. */
    return publication.add({{22},true});
  });
  check(publication.store_if_disjoint({{22},true}, disjoint, [&]() noexcept {
          begin_read.set_value();
          attempting.wait();
          using namespace std::chrono_literals;
          check(reader.wait_for(25ms) == std::future_status::timeout,
                "new binding cannot finish inside the registered store boundary");
          return store();
        }) && stored,
        "disjoint existing evaluator admits an exclusive store");
  const auto added = reader.get();
  check(added != 0 && !publication.store_if_disjoint({{22},true}, disjoint, store),
        "newly registered evaluator is seen on the next store");

  ReaderCensus retirement;
  const auto retiring = retirement.add({{77},true});
  std::promise<void> destroy_entered, destroy_release;
  auto entered = destroy_entered.get_future();
  auto release = destroy_release.get_future();
  auto retiring_task = std::async(std::launch::async, [&] {
    retirement.retire(retiring, [&]() noexcept {
      destroy_entered.set_value();
      release.wait();
    });
  });
  entered.wait();
  const auto during = retirement.inspect(retiring,{{22},true});
  bool premature_store=false;
  const auto publish=[&]() noexcept {premature_store=true;return true;};
  const bool refused=!retirement.store_if_disjoint({{22},true},retiring,publish);
  const bool empty_refused=!retirement.store_if_disjoint({{22},true},0,publish);
  destroy_release.set_value();
  retiring_task.get();
  check(during.self && during.readers==1 && !during.complete &&
        refused && empty_refused && !premature_store,
        "retiring reader remains visible and blocks even disjoint stores");
  const auto after=retirement.inspect(retiring,{{22},true});
  check(after.complete && !after.self && after.readers==0 &&
        retirement.store_if_disjoint({{22},true},0,publish),
        "store admitted only after completed destruction");

  ReaderCensus stale_retirement;
  const auto stale=stale_retirement.add({{77},true});
  bool update_refused=false;
  stale_retirement.retire(stale,[&]() noexcept {
    update_refused=!stale_retirement.update(stale,{{99},true});
  });
  const auto stale_after=stale_retirement.inspect(stale,{});
  check(update_refused && !stale_after.self && !stale_after.complete,
        "retiring generation cannot become complete by rebind");

  ReaderCensus reentrant;
  const auto nested_id=reentrant.add({{77},true});
  bool nested_callback=false,nested_still_retiring=false;
  reentrant.retire(nested_id,[&]() noexcept {
    reentrant.retire(nested_id,[&]() noexcept {nested_callback=true;});
    const auto observed=reentrant.inspect(nested_id,{});
    nested_still_retiring=observed.self && !observed.complete;
  });
  check(nested_callback && nested_still_retiring &&
        !reentrant.inspect(nested_id,{}).self && !reentrant.inspect(0,{}).complete,
        "invalid duplicate retirement cannot remove the first retirement record");
}

static void reader_deferred_retirement_contract()
{
  using blender::bke::multires_journal::ReaderCensus;
  ReaderCensus census;
  const auto generation=census.add({{77},true});
  int stores=0;
  const auto store=[&]() noexcept { ++stores; return true; };
  check(census.defer_retirement(generation),"GPU generation enters deferred retirement");
  const auto queued=census.inspect(generation,{{22},true});
  check(queued.self && queued.readers==1 && !queued.complete &&
        !census.store_if_disjoint({{22},true},generation,store) &&
        !census.store_if_disjoint({{22},true},0,store) && stores==0,
        "queued disjoint reader blocks both store admission routes");
  bool destroying=false;
  census.retire(generation,[&]() noexcept {
    const auto state=census.inspect(generation,{});
    destroying=state.self && !state.complete &&
      !census.store_if_disjoint({{22},true},0,store);
  });
  const auto retired=census.inspect(generation,{});
  check(destroying && retired.complete && !retired.self &&
        census.store_if_disjoint({{22},true},0,store) && stores==1,
        "queued generation disappears only after real destructor");
  ReaderCensus stale;
  const auto id=stale.add({{77},true});
  check(stale.defer_retirement(id) && !stale.update(id,{{99},true}),
        "queued generation cannot rebind");
  stale.remove(id);
  check(stale.inspect(id,{}).self && !stale.inspect(id,{}).complete,
        "ordinary removal cannot erase queued retirement");
  stale.retire(id,[]() noexcept {});
  check(!stale.inspect(id,{}).self && !stale.inspect(id,{}).complete,
        "actual retirement removes record but invalid lifecycle stays fail-closed");
  ReaderCensus duplicate;
  const auto d=duplicate.add({{77},true});
  check(duplicate.defer_retirement(d) && !duplicate.defer_retirement(d),
        "duplicate queue transition refused");
  duplicate.retire(d,[]() noexcept {});
  check(!duplicate.inspect(d,{}).complete,"duplicate queue invalidates census");
}

static void reader_batch_contract()
{
  using blender::bke::multires_journal::ReaderCensus;
  ReaderCensus census;
  const auto generation=census.add({{77},true});
  int stores=0;
  const auto store=[&]() noexcept { ++stores; return true; };
  {
    const auto outer=census.begin_batch();
    check(census.inspect(generation,{{22},true}).active_batches==1,
          "batch visible before dispatch");
    {
      const auto inner=census.begin_batch();
      check(census.inspect(generation,{{22},true}).active_batches==2,
            "nested batch counted");
      auto writer=std::async(std::launch::async,[&] {
        return census.store_if_disjoint({{22},true},generation,store);
      });
      check(!writer.get() && stores==0,"concurrent store refused, not blocked by worker batch");
      auto observer=std::async(std::launch::async,[&] {
        return census.inspect(generation,{{22},true}).active_batches;
      });
      check(observer.get()==2,"worker can inspect while parent batch active");
    }
    check(!census.store_if_disjoint({{22},true},generation,store) && stores==0,
          "inner exit cannot release outer");
  }
  check(census.store_if_disjoint({{22},true},generation,store) && stores==1,
        "quiescent disjoint store admitted");
  try {
    const auto batch=census.begin_batch();
    throw 1;
  }
  catch (int) {}
  check(census.inspect(generation,{{22},true}).active_batches==0,
        "exception releases batch");
  /* A batch starting during the callback cannot enter until the store
   * releases its existing registry mutex. */
  std::promise<void> entered,release,attempted;
  auto entered_f=entered.get_future();
  auto release_f=release.get_future();
  auto attempted_f=attempted.get_future();
  auto writer=std::async(std::launch::async,[&] {
    return census.store_if_disjoint({{22},true},generation,[&]() noexcept {
      entered.set_value();
      release_f.wait();
      return true;
    });
  });
  entered_f.wait();
  auto reader=std::async(std::launch::async,[&] {
    attempted.set_value();
    const auto batch=census.begin_batch();
    return census.inspect(generation,{{22},true}).active_batches;
  });
  attempted_f.wait();
  const bool blocked=reader.wait_for(std::chrono::milliseconds(30))==std::future_status::timeout;
  release.set_value();
  check(writer.get() && reader.get()==1 && blocked,"store excludes new batch entry");
  check(census.inspect(generation,{{22},true}).active_batches==0,
        "all batch scopes released");
}

int main()
{
  transfer_contract();
  reader_census_contract();
  reader_deferred_retirement_contract();
  reader_batch_contract();
  /* Two reader equations share one writer. The exact solution must also
   * preserve the zero-response constraint on the second reader. */
  std::vector<float> coupled;
  const std::vector<std::vector<double>> matrix{{0.5,0.5},{0.5,-0.5}};
  check(blender::bke::multires_corrections::solve_tangent_low(
        matrix,{0x1p-24,0.0},coupled) && coupled.size()==2 &&
        coupled[0]==0x1p-24f && coupled[1]==0x1p-24f,
        "D3d coupled shared writer and exact zero constraint");
  constexpr int uid=7, level=4;
  constexpr uint32_t area=81;
  const AxisRecord a{uid,11,level,10,{1,2,3},0x33800000};
  const Record b{uid,22,level,11,{4,5,6},{0,0x33800000,0}};
  const AxisRecord c{uid,33,level,12,{7,8,9},0xb3800000};
  auto changed=a; changed.expected_high[0]=10; changed.tangent_z=0x34000000;
  const auto before=[&](const auto &r) {
    return r.corner_id==11 ? r.expected_high==a.expected_high :
           r.corner_id==22 ? r.expected_high==b.expected_high : r.expected_high==c.expected_high;
  };
  const auto after=[&](const auto &r) {
    return r.corner_id==11 ? r.expected_high==changed.expected_high : before(r);
  };
  const CorrectionState prior{{a},{b}};
  CorrectionState out;
  check(reconcile_corrections(prior, {}, {}, {}, uid, level, area, before, before, out) &&
        out.axis.size()==1 && out.low.size()==1 && same_axis_record(out.axis[0],a) &&
        same_record(out.low[0],b), "D3 prior baseline exact no-edit");
  check(!reconcile_corrections(prior, {}, {}, {}, uid, level, area, after, after, out) &&
        out.axis.size()==1 && out.low.size()==1 && same_axis_record(out.axis[0],a) &&
        same_record(out.low[0],b), "D3 stale prior refuses without changing output");
  const Record shared{uid,11,level,10,a.expected_high,{0x33800000,0,0}};
  const CorrectionState both{{a},{shared}};
  CorrectionState both_out;
  check(!reconcile_corrections(both, {{11,10}}, {{a,changed}}, {},
        uid,level,area,before,after,both_out) &&
        both_out.axis.empty() && both_out.low.empty(), "D3 shared key requires both edits");
  check(reconcile_corrections(both, {{11,10}}, {{a,std::nullopt}}, {{shared,std::nullopt}},
        uid,level,area,before,after,both_out) && both_out.axis.empty() && both_out.low.empty(),
        "D3b trial explicitly revokes both stale terms");
  auto next_shared=shared; next_shared.expected_high=changed.expected_high;
  next_shared.low[0]=0x33000000;
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.low.size()==1 &&
        same_record(both_out.low[0],next_shared), "D3c replace stale Low with solved term");
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.axis.size()==1 &&
        same_axis_record(both_out.axis[0],changed) && same_record(both_out.low[0],next_shared),
        "D3d2 regenerated Axis and Low share final High");
  auto stale_solution=next_shared; stale_solution.expected_high=shared.expected_high;
  check(!reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,stale_solution}},
        uid,level,area,before,after,both_out) && both_out.low.size()==1 &&
        same_record(both_out.low[0],next_shared), "D3c stale solved High preserves prior output");
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.axis.size()==1 &&
        both_out.low.size()==1 && same_axis_record(both_out.axis[0],changed) &&
        same_record(both_out.low[0],next_shared), "D3 explicit paired edit at shared key");
  check(reconcile_corrections(prior,{{11,10},{33,12}},{{a,changed},{std::nullopt,c}},{},
          uid,level,area,before,after,out) &&
          out.axis.size()==2 && same_axis_record(out.axis[0],changed) &&
          same_axis_record(out.axis[1],c) && out.low.size()==1 && same_record(out.low[0],b),
          "paired update and untouched Low");
  const auto intact=[&](){return out.axis.size()==2 && same_axis_record(out.axis[0],changed) &&
     same_axis_record(out.axis[1],c) && out.low.size()==1 && same_record(out.low[0],b);};
  check(!reconcile_corrections(prior,{{11,10},{22,11}},{{a,changed}},{},
        uid,level,area,before,after,out) && intact(), "Low refusal leaves Axis output untouched");
  auto stale=a; stale.tangent_z=0x34000000;
  check(!reconcile_corrections(prior,{{11,10}},{{stale,changed}},{},
        uid,level,area,before,after,out) && intact(), "stale Axis expected bits");
  check(!reconcile_corrections(prior,{{33,12}},{{std::nullopt,c}},{},
        uid,level,area,before,after,out) && intact(), "retained Axis High changed");
  auto edge=c; edge.sample=0;
  check(!reconcile_corrections(prior,{{11,10},{33,0}},{{a,changed},{std::nullopt,edge}},{},
        uid,level,area,before,after,out) && intact(), "edge Axis refused");
  auto invalid=changed; invalid.tangent_z=0x7f800000;
  check(!reconcile_corrections(prior,{{11,10}},{{a,invalid}},{},
        uid,level,area,before,after,out) && intact(), "nonfinite Axis refused");
  const CorrectionState committed=out;
  check(reconcile_corrections(committed,{{11,10},{22,11}},{{changed,std::nullopt}},{{b,std::nullopt}},
        uid,level,area,after,after,out) && out.axis.size()==1 &&
        same_axis_record(out.axis[0],c) && out.low.empty(), "second commit explicit revoke");
  check(reconcile_corrections(out,{{33,12}},{{c,std::nullopt}},{},
        uid,level,area,after,after,out) && out.axis.empty() && out.low.empty(),
        "aliased input/output safe exact empty");
}
