/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_position_upload.hh"
#include <cstdlib>
#include <iostream>
using namespace stable01_smooth;
struct Point {float x,y,z;};
static void check(bool valid) {if (!valid) std::abort();}
int main()
{
  std::vector<Point> a(4096,{0,0,0}),b=a,gpu=a;
  std::vector<int> dirty={5,6,100};
  auto p=plan_position_upload(a,b,dirty,false);
  check(p.full && p.points==a.size());
  p=plan_position_upload(a,b,{},true);
  check(!p.full && p.points==0 && p.ranges.empty());
  gpu[5].z=9; gpu[6].x=7; gpu[100].y=5;
  a[7].z=1; a[102].y=2; a[2000].x=-0.0f;
  p=plan_position_upload(a,b,dirty,true);
  check(!p.full && p.ranges.size()==3 && p.points==7);
  for (const auto &r:p.ranges)
    for (size_t i=r.begin;i<r.end;++i) gpu[i]=a[i];
  check(std::memcmp(gpu.data(),a.data(),a.size()*sizeof(Point))==0);
  p=plan_position_upload(a,b,dirty,true,true);
  check(p.full);
  b=a;
  for (size_t i=0;i<a.size();i+=32) a[i].z=1;
  p=plan_position_upload(a,b,{},true);
  check(p.full); // too many scattered copies
  b=a;
  for (auto &v:a) v.y=3;
  p=plan_position_upload(a,b,{},true);
  check(p.full); // near-full update
  a.resize(10);
  p=plan_position_upload(a,b,{},true);
  check(p.full && p.points==10);
  std::cout<<"STABLE01_POSITION_UPLOAD_OK\n";
}
