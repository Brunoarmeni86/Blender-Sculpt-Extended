/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "compact_mesh_normal_halo.hh"
#include <cassert>
#include <iostream>
#include <set>

using blender::draw::pbvh::compact_normal_halo::Index;
int main()
{
  Index index;
  /* Leaf 0 owns 0 and shared 1. Leaf 1 consumes 1, owns 2/3.
   * Leaf 2 consumes 3. Ring includes unique 2, which must map to leaf 1. */
  const auto shared = [](auto emit) { return emit(1) && emit(3) && emit(1); };
  const auto ring = [](int v, auto emit) {
    return v == 1 ? emit(0) && emit(2) : emit(2) && emit(4);
  };
  const auto members = [](auto emit) {
    return emit(0,0) && emit(1,0) && emit(1,1) && emit(2,1) &&
           emit(3,1) && emit(3,2) && emit(4,2) && emit(9,2);
  };
  assert(index.build(shared, ring, members));
  assert(index.ready() && index.size() == 7);
  std::set<int> nodes;
  auto mark = [&](int n) { nodes.insert(n); return true; };
  assert(index.visit(1, true, mark) && nodes == std::set<int>({0,1}));
  nodes.clear();
  assert(index.visit(2, true, mark) && nodes == std::set<int>({1}));
  assert(index.visit(9, false, mark));
  assert(!index.visit(9, true, mark));
  assert(!index.visit(1, true, [](int) { return false; }));
  assert(!index.build(shared, ring, members, 2, 20) && !index.ready() && index.size() == 0);
  assert(!index.build(shared, ring, members, 30, 2) && !index.ready());
  assert(!index.build(shared, ring, [](auto emit) { return emit(1,0); }) && !index.ready());
  assert(index.build([](auto) { return true; }, ring, members) && index.size() == 0);
  assert(index.visit(9, false, mark) && !index.visit(9, true, mark));
  index.clear();
  assert(!index.visit(1, false, mark));
  std::cout << "COMPACT_MESH_NORMAL_HALO PASS\n";
}
