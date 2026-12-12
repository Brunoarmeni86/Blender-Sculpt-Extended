/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "polypaint_cpu_math.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <memory>

using namespace blender::bke::multires_polypaint_cpu;
int main()
{
  using Pixel=float[4];
  const float patch[4][4]={{-0.0f,.125f,-.5f,1},{.2f,.75f,1.3f,.25f},
                           {.8f,-.2f,2,.5f},{1,.1f,-0.0f,0}};
  for (const int side : {2,3,5,17,65,257}) {
    const int area=side*side;
    std::unique_ptr<Pixel[]> actual(new Pixel[area]),expected(new Pixel[area]);
    for (int y=0;y<side;++y)
      for (int x=0;x<side;++x)
        sample_patch(patch,float(x)/float(side-1),float(y)/float(side-1),
                     expected[y*side+x]);
    std::memset(actual.get(),0xA5,size_t(area)*sizeof(Pixel));
    assert(!fill_patch_rows(patch,side,-1,side,actual.get()));
    assert(!fill_patch_rows(patch,side,0,side+1,actual.get()));
    assert(reinterpret_cast<unsigned char *>(actual.get())[0]==0xA5);
    assert(fill_patch_rows(patch,side,0,side/2,actual.get()));
    assert(fill_patch_rows(patch,side,side/2,side,actual.get()));
    assert(std::memcmp(actual.get(),expected.get(),size_t(area)*sizeof(Pixel))==0);
  }
  std::cout<<"POLYPAINT_DIRECT_FILL PASS\n";
}
