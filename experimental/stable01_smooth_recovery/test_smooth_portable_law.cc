/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_portable_law.hh"
#include "historical/d13_smooth_recovery.hh"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>
using namespace stable01_smooth::portable;
using namespace sculpt_physics::smooth_recovery_d13;
static void check(bool valid){if(!valid)std::abort();}
int main()
{
  // 1-D chain, active subset and fixed collar.
  const std::vector<Vec> start={{0,0,0},{1,0,0},{2,0,1},{3,0,0},{4,0,0}};
  const int offsets[]={0,1,3,5,7,8},neighbors[]={1,0,2,1,3,2,4,3};
  const int active[]={1,2,3};
  auto run=[&](Policy policy){
    auto p=start;
    Vec staged[3];
    const auto schedule=plan(policy,10,3);
    for(int pass=0;pass<schedule.executed;++pass){
      for(int i=0;i<3;++i)
        staged[i]=laplacian(p.data(),offsets,neighbors,active[i],0.5f,schedule.kernel_mode,1,1);
      for(int i=0;i<3;++i)p[active[i]]=staged[i];
    }
    check(std::memcmp(&p.front(),&start.front(),sizeof(Vec))==0);
    check(std::memcmp(&p.back(),&start.back(),sizeof(Vec))==0);
    for(const auto &v:p)check(std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z));
    check(p[2].z>=0 && p[2].z<1);
    return p;
  };
  auto classic=run(Policy::Classic),repeat=run(Policy::Classic),a3=run(Policy::Original);
  check(std::memcmp(classic.data(),repeat.data(),classic.size()*sizeof(Vec))==0);
  check(std::memcmp(classic.data(),a3.data(),classic.size()*sizeof(Vec))!=0);
  const int empty[]={0,0};
  auto unchanged=laplacian(start.data(),empty,neighbors,0,1,0,1,1);
  check(std::memcmp(&unchanged,start.data(),sizeof(Vec))==0);
  std::cout<<"STABLE01_PORTABLE_LAW_CPU_OK\n";
}
