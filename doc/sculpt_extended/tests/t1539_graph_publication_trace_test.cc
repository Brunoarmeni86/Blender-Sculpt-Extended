/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "intern/deg_sculpt_publication_trace.hh"
#include <cstdlib>
#include <cstdio>
using blender::deg::SculptPublicationTrace;
static void check(bool b) { if (!b) std::abort(); }
static void root(SculptPublicationTrace &g,uint64_t serial,bool prior=false) {
  check(g.begin_root({serial,1,2,3,0x3f000000},prior));
  g.entry_attempt();g.entry_attempt(); // same entry can be deduplicated by native Set
  g.end_root(serial);
}
int main() {
  SculptPublicationTrace a(true),b(true),off(false);
  check(!off.begin_root({1,1,2,3,0},false));
  off.entry_attempt();check(!off.observe(1).single_root());
  root(a,17);root(b,17);
  auto x=a.observe(100),y=b.observe(103);
  check(x.single_root()&&y.single_root()&&x.graph!=y.graph&&x.batch!=y.batch);
  check(x.entry_attempts==2 && y.entry_attempts==2);
  check(x.root.owner==1&&x.root.source==2&&x.root.member==3&&x.root.target_bits==0x3f000000);
  check(!a.begin_root({1,0,2,3,0},false));
  a.finish_evaluation();check(!a.observe(101).single_root());
  root(a,18);check(a.observe(109).single_root());
  root(a,19,true);check(!a.observe(110).single_root()&&a.observe(110).mixed);
  a.finish_evaluation();
  root(a,20);auto before=a.observe(111);a.relation_change();
  check(!a.observe(111).single_root()&&before.relations!=a.observe(111).relations);
  a.finish_evaluation();root(a,21);a.external_tag();check(!a.observe(112).single_root());
  a.finish_evaluation();a.entry_attempt();root(a,22,true);check(!a.observe(113).single_root());
  a.finish_evaluation();check(a.begin_root({23,1,2,3,0},false));a.entry_attempt();
  check(!a.observe(114).single_root());check(!a.begin_root({24,1,2,3,0},false));a.end_root(23);
  check(!a.observe(114).single_root());
  a.finish_evaluation();root(a,25);check(!a.observe(0).single_root());
  check(a.observe(200).single_root());
  std::weak_ptr<const blender::bke::multires_journal::LifetimeWitness::State> weak;
  { SculptPublicationTrace c(true);weak=c.witness();check(!weak.expired()); }
  check(weak.expired());
  std::puts("AUDIT12_GRAPH_PROVENANCE_PASS");
}
