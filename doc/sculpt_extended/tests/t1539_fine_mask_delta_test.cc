/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_fine_mask_delta.hh"
#include <array>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>
using blender::bke::multires_journal::apply_fine_mask_delta;
static void check(bool b){if(!b)std::abort();}
static void test_independent_mask_refine()
{
  using blender::bke::multires_journal::refine_mask_from_own_lattice;
  const float source[9] = {-0.0f, 0.25f, 0.0f, 0.5f, 1.0f, 0.5f, 0.0f, 0.25f, 0.0f};
  float same[9]{};
  float fine[25]{};
  refine_mask_from_own_lattice(source, 3, same, 3);
  refine_mask_from_own_lattice(source, 3, fine, 5);
  for (int y = 0; y < 3; ++y) {
    for (int x = 0; x < 3; ++x) {
      if (same[y*3+x] != source[y*3+x] || fine[y*10+x*2] != source[y*3+x]) std::abort();
    }
  }
  if (!std::signbit(same[0]) || !std::signbit(fine[0]) ||
      fine[12] != 1.0f || fine[6] != 0.4375f) std::abort();
}

int main(){
  test_independent_mask_refine();
  std::array<float,25> fine{},original{};
  for(int y=0;y<5;++y)for(int x=0;x<5;++x)
    fine[y*5+x]=.25f+float((x+y)%2)*.125f;
  original=fine;
  std::array<float,9> coarse{},scratch{};
  coarse.fill(.25f);
  check(!apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  check(std::memcmp(fine.data(),original.data(),sizeof(fine))==0);
  coarse[4]=.75f;
  check(apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  for(int y=0;y<5;++y)for(int x=0;x<5;++x){
    const float wx=1.0f-float(std::abs(x-2))*.5f;
    const float wy=1.0f-float(std::abs(y-2))*.5f;
    const float expected=original[y*5+x]+.5f*wx*wy;
    check(fine[y*5+x]==expected);
  }
  check(!apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  coarse[4]=.25f;
  check(apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  check(fine==original);
  for(int stride:{1,2,4,8}) {
    const int side=2*stride+1;
    std::vector<float> data(side*side,.5f);
    coarse.fill(.75f);
    check(apply_fine_mask_delta(data.data(),side,coarse.data(),3,scratch.data()));
    for(float v:data) check(v==.75f);
  }
  fine.fill(.9f);for(int y=0;y<3;++y)for(int x=0;x<3;++x)fine[y*10+x*2]=.25f;
  coarse.fill(1.0f);
  check(apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  for(float v:fine)check(v==1.0f);
  // Non-binary values must reproduce exact edited anchors, even with rounding.
  fine.fill(.91f);
  coarse.fill(.12f);
  check(apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  for(int y=0;y<3;++y)for(int x=0;x<3;++x)check(fine[y*10+x*2]==coarse[y*3+x]);
  check(!apply_fine_mask_delta(fine.data(),5,coarse.data(),3,scratch.data()));
  std::puts("AUDIT14_FINE_MASK_DELTA_PASS");
}
