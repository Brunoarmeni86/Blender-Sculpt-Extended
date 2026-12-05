/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_faceset_subdivision_map.hh"
#include <cmath>
#include <cstdlib>
#include <vector>
#include <cstdio>

int main()
{
  using blender::bke::multires_journal::faceset_subdivision_source;
  for (int a=1; a<=12; ++a) {
    for (int b=a; b<=12; ++b) {
      for (int c=b+1; c<=13; ++c) {
        const int old_side=(1<<(a-1))+1, mid=(1<<(b-1))+1, side=(1<<(c-1))+1;
        std::vector<int> reference(mid);
        for (int i=0; i<mid; ++i) {
          reference[i]=int(std::round(float(i)*float(old_side-1)/float(mid-1)));
        }
        for (int i=0; i<side; ++i) {
          const int expected=reference[int(std::round(float(i)*float(mid-1)/float(side-1)))];
          const int actual=faceset_subdivision_source(i,old_side,mid,side);
          if (actual!=expected || actual<0 || actual>=old_side) std::abort();
        }
      }
    }
  }
  std::puts("AUDIT14_FACESET_SUBDIVISION_MAP_PASS");
}
