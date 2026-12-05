/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_mask_address.hh"
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <vector>
using blender::bke::multires_journal::mask_sample_index;
static void check(bool b){if(!b)std::abort();}
int main(){
  check(mask_sample_index(2,.5f,.5f)==4);
  check(mask_sample_index(3,.5f,.5f)==12);
  check(mask_sample_index(13,1,1)==4097*4097-1);
  check(mask_sample_index(0,0,0)==-1);
  check(mask_sample_index(14,0,0)==-1);
  check(mask_sample_index(3,-.25f,0)==-1);
  check(mask_sample_index(3,0,std::numeric_limits<float>::quiet_NaN())==-1);
  for(int source=1;source<=7;++source) {
    const int intervals=1<<(source-1);
    for(int target=source;target<=8;++target) {
      const int stride=1<<(target-source), side=(1<<(target-1))+1;
      std::vector<int> mask(side*side,-1);
      for(int y=0;y<=intervals;++y)for(int x=0;x<=intervals;++x){
        const int index=mask_sample_index(target,float(x)/intervals,float(y)/intervals);
        check(index==(y*stride)*side+x*stride);
        check(mask[index]==-1);mask[index]=1;
      }
      for(int y=0;y<side;++y)for(int x=0;x<side;++x)
        check(mask[y*side+x]==((x%stride==0&&y%stride==0)?1:-1));
    }
  }
  std::puts("AUDIT14_MASK_ADDRESS_PASS");
}
