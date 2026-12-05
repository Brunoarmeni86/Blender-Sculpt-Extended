/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_subdivide_scratch_v04.hh"
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
using blender::bke::multires_layers::subdivide_scratch_v04::prepare_grid;
struct Grid {int totdisp;float (*disps)[3];};
static void check(bool v){if(!v)std::abort();}
int main(){
  float a[2][3]={{-0.0f,1,-1},{2,-0.0f,4}},b[2][3],c[2][3],zero[2][3]{};
  std::memcpy(b,a,sizeof(a));std::memcpy(c,a,sizeof(a));
  Grid old{2,a},scratch{2,b},compact{2,c},allocated{2,zero},absent{2,nullptr};
  check(prepare_grid(old,&allocated));
  check(prepare_grid(scratch,&absent,true));
  check(std::memcmp(a,b,sizeof(a))==0);
  check(!std::signbit(b[0][0]));
  check(prepare_grid(compact,&absent));
  check(std::signbit(c[0][0]));
  c[1][2]=std::numeric_limits<float>::infinity();
  check(!prepare_grid(compact,&absent,true));
  check(absent.disps==nullptr);
  std::puts("AUDIT14_SPARSE_SUBDIVISION_SCRATCH_PASS");
}
