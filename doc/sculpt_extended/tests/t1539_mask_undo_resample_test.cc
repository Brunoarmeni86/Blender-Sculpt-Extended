/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_mask_undo_resample.hh"
#include <array>
#include <cstdlib>
#include <cstdio>
#include <utility>
using blender::bke::multires_journal::resample_mask_undo_original;
static void check(bool b) { if (!b) std::abort(); }
int main()
{
  const std::array<float,9> old{{0,.125f,.25f,.375f,.5f,.625f,.75f,.875f,1}};
  std::array<float,25> live{}, snapshot{};
  snapshot.fill(.25f);
  resample_mask_undo_original(old.data(),3,live.data(),5);
  const int index[5]={0,1,1,2,2};
  for(int y=0;y<5;++y) for(int x=0;x<5;++x)
    check(live[y*5+x]==old[index[y]*3+index[x]]);
  const auto previous=live;
  for(size_t i=0;i<live.size();++i) std::swap(live[i],snapshot[i]);
  check(snapshot==previous);
  for(size_t i=0;i<live.size();++i) std::swap(live[i],snapshot[i]);
  check(live==previous);
  std::array<float,9> reduced{},same{};
  resample_mask_undo_original(live.data(),5,reduced.data(),3);
  resample_mask_undo_original(old.data(),3,same.data(),3);
  check(reduced==old && same==old);
  std::puts("AUDIT12_MASK_UNDO_RESAMPLE_PASS");
}
