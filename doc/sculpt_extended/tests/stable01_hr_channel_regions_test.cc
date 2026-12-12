/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_sculpt_facesets_shared_edit.hh"
#include "polypaint_cpu_math.hh"
#include <cassert>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

using namespace blender::bke;
int main()
{
  // Exercise dyadic and non-dyadic strides supported by legacy paint
  // (master interval divisible by paint interval).
  for (int side : {2,3,5,9,17,33,65,129,257,4097}) {
    for (int stride=1;stride<=4096/(side-1);stride*=2) {
      const int fine=(side-1)*stride+1;
      int last=0;
      for (int x=0;x<side;++x) {
        const auto range=facesets_shared::point_owner_range(x,side,stride);
        assert(range.begin==last && range.end>range.begin);
        for (int p=range.begin;p<range.end;++p)
          assert(facesets_shared::nearest_point_owner(p,0,side,stride)==x);
        last=range.end;
      }
      assert(last==fine);
      // Exact nested live address equals the legacy float UV route.
      for (int x=0;x<side;++x)
        assert(int(std::round((float(x)/float(side-1))*float(fine-1)))==x*stride);
    }
  }
  for (int stride : {1,2,4,8}) {
    constexpr int live=9;
    const int fine=(live-1)*stride+1;
    std::vector<int> before(fine*fine),old,newer;
    for (int i=0;i<fine*fine;++i) before[i]=1+i%7;
    old=before;newer=before;
    std::vector<float> factors(live*live);
    for (int i=0;i<live*live;++i) factors[i]=(i%5==0)?1.0f:0.0f;
    factors[1]=std::numeric_limits<float>::quiet_NaN();
    for (int y=0;y<fine;++y) for (int x=0;x<fine;++x)
      if (factors[facesets_shared::nearest_point_owner(x,y,live,stride)]>.5f)
        old[y*fine+x]=8;
    for (int y=0;y<live;++y) for (int x=0;x<live;++x) {
      if (!(factors[y*live+x]>.5f)) continue;
      const auto xr=facesets_shared::point_owner_range(x,live,stride);
      const auto yr=facesets_shared::point_owner_range(y,live,stride);
      for (int py=yr.begin;py<yr.end;++py)
        for (int px=xr.begin;px<xr.end;++px) newer[py*fine+px]=8;
    }
    assert(old==newer);
  }
  using Pixel=float[4];
  Pixel source[25];
  for (int i=0;i<25;++i) for (int c=0;c<4;++c)
    source[i][c]=i%3==0?-0.0f:float(i-c)*.1234567f;
  for (int n : {2,3,5,9,17,65,257}) {
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
      const float u=float(x)*4.0f/float(n-1),v=float(y)*4.0f/float(n-1);
      const int x0=int(u),y0=int(v),x1=std::min(x0+1,4),y1=std::min(y0+1,4);
      const float fx=u-x0,fy=v-y0;
      Pixel expected{},actual{};
      for (int c=0;c<4;++c) {
        const float a=source[y0*5+x0][c]*(1-fx)+source[y0*5+x1][c]*fx;
        const float b=source[y1*5+x0][c]*(1-fx)+source[y1*5+x1][c]*fx;
        expected[c]=a*(1-fy)+b*fy;
      }
      multires_polypaint_cpu::resample_pixel(source,5,
          multires_polypaint_cpu::resample_coordinate(x,5,n),
          multires_polypaint_cpu::resample_coordinate(y,5,n),actual);
      assert(std::memcmp(expected,actual,sizeof(Pixel))==0);
    }
  }
  std::cout<<"HR_CHANNEL_REGIONS PASS\n";
}
