/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_cuda.hh"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace stable01_smooth;
using namespace sculpt_physics::smooth_recovery_d13;
static void check(bool valid) {if (!valid) std::abort();}
int main(int argc,char **argv)
{
  check(argc==2);
  const auto policy=parse(argv[1]);
  check(policy==Policy::Classic || policy==Policy::Original);
  Workset w;
  constexpr int side=32;
  const int center=(side/2)*side+side/2;
  for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
    const int v=y*side+x;
    w.positions.push_back({float(x),float(y),v==center?1.0f:0.0f});
    w.offsets.push_back(int(w.neighbors.size()));
    if(x>0) w.neighbors.push_back(v-1);
    if(x+1<side) w.neighbors.push_back(v+1);
    if(y>0) w.neighbors.push_back(v-side);
    if(y+1<side) w.neighbors.push_back(v+side);
    if(std::abs(x-side/2)<=3 && std::abs(y-side/2)<=3) {
      w.active.push_back(v); w.weights.push_back(0.875f); w.normals.push_back({0,0,1});
    }
  }
  w.offsets.push_back(int(w.neighbors.size()));
  w.radius=50; w.reference_edge=1;
  std::vector<Point> a,b;
  check(solve_cuda(w,policy,a));
  check(solve_cuda(w,policy,b));
  check(a.size()==w.active.size() && b.size()==a.size());
  check(std::memcmp(a.data(),b.data(),a.size()*sizeof(Point))==0);
  for(size_t i=0;i<w.active.size();++i) if(w.active[i]==center)
    check(a[i].z>=0 && a[i].z<0.5f);
  /* Identical CSR must not imply identical positions: native writes, Undo and
   * clip can all change coordinates between calls. */
  w.positions[center].z=0.0f;
  check(solve_cuda(w,policy,b));
  for (const Point &p : b) check(p.z==0.0f);
  w.positions[center].z=1.0f;
  check(solve_cuda(w,policy,b));
  check(std::memcmp(a.data(),b.data(),a.size()*sizeof(Point))==0);
  /* Same dimensions, different CSR contents: compare against restored input
   * and ensure the changed graph is actually consumed. */
  const int slot=w.offsets[center];
  const int saved=w.neighbors[slot];
  w.neighbors[slot]=center;
  check(solve_cuda(w,policy,b));
  check(std::memcmp(a.data(),b.data(),a.size()*sizeof(Point))!=0);
  w.neighbors[slot]=saved;
  check(solve_cuda(w,policy,b));
  check(std::memcmp(a.data(),b.data(),a.size()*sizeof(Point))==0);
  /* Compare optimized transfer against full upload with moving active sets,
   * outside-collar edits and simulated native clip/Undo corrections. */
  for (int dab=0;dab<8;++dab) {
    w.positions[center].z=float(dab)*0.125f;
    w.positions[center+4].z=float(dab)*0.25f;
    w.positions[0].z=float(dab)*0.5f;
    if (dab==4) {
      for (int &v:w.active) ++v;
    }
    w.force_full_positions=false;
    check(solve_cuda(w,policy,a));
    w.force_full_positions=true;
    check(solve_cuda(w,policy,b));
    check(a.size()==b.size() && std::memcmp(a.data(),b.data(),a.size()*sizeof(Point))==0);
    w.force_full_positions=false;
  }
  w.active[1]=w.active[0];
  check(!solve_cuda(w,policy,b) && b.empty());
  std::printf("STABLE01_NATIVE_CUDA_BRIDGE_OK policy=%s\n",name(policy));
}
