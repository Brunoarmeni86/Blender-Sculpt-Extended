/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_facesets_edit_math_rc10.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_facesets_grid_undo_v17.hh"
#include <cassert>
#include <cstdio>
#include <algorithm>
#include <array>

struct Grid {
  int *ids = nullptr;
  int level = 7, totid = 0, uniform_id = 1;
};
struct Allocation {
  static int live;
  static int allocations;
  static int *allocate(int count) { ++live; ++allocations; return new int[count]; }
  static void free(int *ids) { --live; delete[] ids; }
};
int Allocation::live = 0;
int Allocation::allocations = 0;
using Snapshot = blender::ed::sculpt_paint::undo::FaceSetGridSnapshotV17<Grid, Allocation>;

int main()
{
  // Exhaustively check four cardinal neighbors, including absent/invalid IDs.
  int combinations = 0;
  for (int current = 1; current <= 3; ++current) {
    for (int a = 0; a <= 3; ++a) for (int b = 0; b <= 3; ++b)
      for (int c = 0; c <= 3; ++c) for (int d = 0; d <= 3; ++d) {
        std::array<int,4> n{a,b,c,d};
        const int yes = int(std::count(n.begin(),n.end(),2));
        const int one = int(std::count(n.begin(),n.end(),1));
        const int three = int(std::count(n.begin(),n.end(),3));
        const int no = one + three;
        int expected = current;
        if (current != 2 && yes > no) expected = 2;
        if (current == 2 && no > yes) expected = one >= three ? 1 : 3;
        assert(facesets_v17_smooth_id(current,2,n.data(),4)==expected);
        std::reverse(n.begin(),n.end());
        assert(facesets_v17_smooth_id(current,2,n.data(),4)==expected);
        ++combinations;
      }
  }
  assert(facesets_v17_smooth_id(2,2,nullptr,0)==2);
  assert(facesets_v17_smooth_id(0,2,nullptr,0)==0);
  constexpr int area = 65*65;
  Grid live[3];
  live[1].ids = Allocation::allocate(area);
  live[1].totid = area;
  std::fill_n(live[1].ids,area,2);
  live[1].ids[17] = 3;
  {
    Snapshot snapshot;
    snapshot.grids.resize(3);
    for (int i=0;i<3;++i) snapshot.capture(i,live[i]);
    assert(Allocation::allocations==2); // One live dense + one dense snapshot.
    assert(snapshot.grids[0].ids==nullptr && snapshot.grids[2].ids==nullptr);
    const auto captured = snapshot.memory_bytes();
    live[0].ids = Allocation::allocate(area);
    live[0].totid = area;
    std::fill_n(live[0].ids,area,4);
    Allocation::free(live[1].ids);
    live[1].ids=nullptr; live[1].totid=0; live[1].uniform_id=5;
    live[2].ids = Allocation::allocate(area);
    live[2].totid = area;
    std::fill_n(live[2].ids,area,6);
    const int allocations = Allocation::allocations;
    for (int iteration=0; iteration<16; ++iteration) {
      for (int i=0;i<3;++i) snapshot.exchange(i,live[i]);
      assert(live[0].ids==nullptr && live[0].uniform_id==1);
      assert(live[1].ids && live[1].ids[17]==3 && live[1].ids[0]==2);
      assert(live[2].ids==nullptr);
      assert(snapshot.memory_bytes()==captured+area*sizeof(int));
      for (int i=0;i<3;++i) snapshot.exchange(i,live[i]);
      assert(live[0].ids && live[0].ids[0]==4);
      assert(live[1].ids==nullptr && live[1].uniform_id==5);
      assert(live[2].ids && live[2].ids[0]==6);
      assert(snapshot.memory_bytes()==captured);
      assert(Allocation::allocations==allocations);
    }
  }
  for (auto &grid:live) if(grid.ids) Allocation::free(grid.ids);
  assert(Allocation::live==0);
  std::printf("FACESETS_V17_REFERENCE_PASS smoothing_cases=%d undo_redo=16\n",combinations);
}
