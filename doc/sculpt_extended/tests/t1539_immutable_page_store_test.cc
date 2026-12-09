/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_immutable_page_store.hh"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <atomic>
using namespace blender::bke::multires_journal;
static void check(bool v) { if(!v) std::abort(); }
static RecoveryPageKey key(uint64_t i) { return {RecoveryDomain::SculptLayer,42,i}; }
static PageImage dense(unsigned char v) {
  return {PageEncoding::Dense,4,1,0,std::vector<unsigned char>(48,v)};
}
int main() {
  ImmutablePageStore store({1,2,3,4}),other({1,2,3,4});
  const auto empty=store.snapshot();
  check(empty.revision()==1&&!empty.page(key(0)));
  auto initial=dense(1),oracle=initial;
  std::vector<ImmutablePageEdit> edits;
  for(uint64_t i=0;i<4096;++i) edits.push_back({key(i*1000000),&initial,&oracle});
  auto r=store.publish(empty,edits);
  check(r.status==PagePublishResult::Published && r.copied_bytes==4096*48);
  auto before=store.snapshot();
  check(before.directory_height()<=14&&!empty.page(key(0)));
  auto first=before.page(key(0)),last=before.page(key(4095000000ULL));
  initial.bytes[0]=99;
  check(first->bytes[0]==1);
  auto changed=dense(7),independent=changed;
  r=store.publish(before,{{key(0),&changed,&independent}});
  check(r.status==PagePublishResult::Published&&r.copied_bytes==48&&r.allocated_nodes<=20);
  auto after=store.snapshot();
  check(after.page(key(4095000000ULL))==last&&after.page(key(0))!=first);
  check(first->bytes[0]==1&&after.page(key(0))->bytes[0]==7);
  check(store.publish(before,{{key(1),&changed,&independent}}).status==PagePublishResult::Stale);
  check(store.publish(after,{{key(0),&changed,&independent}}).status==PagePublishResult::Unchanged);
  check(store.snapshot().revision()==after.revision());
  check(store.publish(after,{{key(1),&changed,&changed}}).status==PagePublishResult::Invalid);
  check(store.publish(after,{{key(1),&changed,&independent},{key(1),&changed,&independent}}).status==PagePublishResult::Invalid);
  auto wrong=independent;wrong.bytes[0]=2;
  check(store.publish(after,{{key(1),&changed,&independent},{key(2),&changed,&wrong}}).status==PagePublishResult::Invalid);
  check(store.publish(after,{{key(1),&changed,&independent}},64).status==PagePublishResult::Budget);
  check(!store.snapshot().page(key(1))&&store.snapshot().revision()==after.revision());
  PageImage absent{PageEncoding::Absent,4,1,0,{}},absent_ref=absent;
  PageImage uniform{PageEncoding::Uniform,4,1,17,{}},uniform_ref=uniform;
  RecoveryPageKey face{RecoveryDomain::FaceSet,1,0};
  check(store.publish(after,{{key(1),&absent,&absent_ref},{face,&uniform,&uniform_ref}}).status==PagePublishResult::Published);
  auto categorical=store.snapshot();
  check(categorical.page(key(1))->encoding==PageEncoding::Absent&&!categorical.page(key(2)));
  check(categorical.page(face)->scalar==17);
  check(store.restore(categorical,other.snapshot())==PagePublishResult::Invalid);
  check(store.restore(categorical,before)==PagePublishResult::Published);
  auto undone=store.snapshot();
  check(undone.revision()>categorical.revision()&&undone.page(key(0))==first&&!undone.page(face));
  check(store.restore(undone,categorical)==PagePublishResult::Published);
  auto redone=store.snapshot();
  check(redone.page(face)==categorical.page(face)&&redone.page(key(0))==after.page(key(0)));
  check(store.publish(categorical,{{key(3),&changed,&independent}}).status==PagePublishResult::Stale);
  std::atomic<int> wins{0};
  auto writer=[&](uint64_t id){
    auto result=store.publish(redone,{{key(id),&changed,&independent}});
    if(result.status==PagePublishResult::Published) ++wins;
    else check(result.status==PagePublishResult::Stale);
  };
  std::thread a(writer,3),b(writer,4);a.join();b.join();
  check(wins==1);
  auto latest=store.snapshot();
  check(bool(latest.page(key(3)))!=bool(latest.page(key(4))));
  check(!redone.page(key(3))&&!redone.page(key(4)));
  {
    ImmutablePageStore shared({10,20,30,40});
    RecoveryPageKey vis_key{RecoveryDomain::Visibility,1,7};
    RecoveryPageKey fs_key{RecoveryDomain::FaceSet,1,7};
    CategoricalRecoveryImage vis{RecoveryDomain::Visibility,RecoveryEncoding::Implicit,2,0,1,{}};
    CategoricalRecoveryImage fs{RecoveryDomain::FaceSet,RecoveryEncoding::Uniform,2,0,19,{}};
    PageImage v,f;
    check(categorical_to_page(vis,v) && categorical_to_page(fs,f));
    auto vref=v,fref=f;
    auto result=shared.publish(shared.snapshot(),{{vis_key,&v,&vref},{fs_key,&f,&fref}});
    check(result.status==PagePublishResult::Published && result.copied_bytes==0);
    const auto snapshot=shared.snapshot();
    CategoricalRecoveryImage back;
    check(page_to_categorical(*snapshot.page(vis_key),vis.domain,back) && back.exact(vis));
    check(page_to_categorical(*snapshot.page(fs_key),fs.domain,back) && back.exact(fs));
    vis.encoding=RecoveryEncoding::Materialized;
    vis.bytes={0xff,0xff,0xff,0xff};
    check(categorical_to_page(vis,v));
    vref=v;
    check(shared.publish(snapshot,{{vis_key,&v,&vref}}).status==PagePublishResult::Published);
    const auto updated=shared.snapshot();
    check(updated.page(fs_key)==snapshot.page(fs_key));
    check(page_to_categorical(*updated.page(vis_key),vis.domain,back) && back.exact(vis));
    auto wrong=v; wrong.samples=4;
    check(!page_to_categorical(wrong,vis.domain,back) && back.exact(vis));
    wrong=v; wrong.level=0;
    check(!page_to_categorical(wrong,vis.domain,back) && back.exact(vis));
    PageImage absent_face{PageEncoding::Absent,9,2,0,{}};
    check(!page_to_categorical(absent_face,RecoveryDomain::FaceSet,back) && back.exact(vis));
    fs.storage_version=1;
    check(!categorical_to_page(fs,f));
    check(shared.restore(updated,snapshot)==PagePublishResult::Published);
    check(shared.snapshot().page(vis_key)==snapshot.page(vis_key));
  }
  {
    /* RC2-shaped detached shadow. A full grid lattice is present, old
     * readers retain their immutable roots while 1/2/4 pages change.
     * This is a byte-store test, NOT native MDisps ownership. */
    ImmutablePageStore rc2({1,2,3,4});
    auto initial_page=PageImage{PageEncoding::Dense,81,4,0,std::vector<unsigned char>(972,1)};
    auto independent_page=initial_page;
    std::vector<ImmutablePageEdit> seed;
    for (uint64_t g=0;g<1156;++g) seed.push_back({key(g+1),&initial_page,&independent_page});
    check(rc2.publish(rc2.snapshot(),seed).status==PagePublishResult::Published);
    const auto old=rc2.snapshot();
    auto old_first=old.page(key(1)), old_last=old.page(key(1156));
    for (const uint64_t count : {1ULL,2ULL,4ULL}) {
      auto expected=rc2.snapshot();
      auto candidate=initial_page;
      candidate.bytes[0]=static_cast<unsigned char>(count+1);
      const auto oracle=candidate;
      std::vector<ImmutablePageEdit> updates;
      for (uint64_t g=1;g<=count;++g) updates.push_back({key(g),&candidate,&oracle});
      const auto result=rc2.publish(expected,updates);
      check(result.status==PagePublishResult::Published && result.copied_bytes==count*972);
      auto next=rc2.snapshot();
      check(next.page(key(1156))==old_last && next.page(key(1))!=old_first);
      check(next.page(key(1))->bytes[0]==count+1 && old_first->bytes[0]==1);
      candidate.bytes[0]=255;
      check(next.page(key(1))->bytes[0]==count+1);
      check(rc2.restore(next,old)==PagePublishResult::Published);
      const auto reversed=rc2.snapshot();
      check(reversed.page(key(1))==old_first && reversed.page(key(1156))==old_last);
      check(rc2.restore(reversed,next)==PagePublishResult::Published);
      check(rc2.snapshot().page(key(1))==next.page(key(1)));
      check(rc2.restore(rc2.snapshot(),old)==PagePublishResult::Published);
    }
    std::puts("D4D8_DETACHED_COW_GRID_LATTICE_PASS authority=0");
  }
  std::puts("AUDIT14_IMMUTABLE_PAGE_STORE_PASS");
}
