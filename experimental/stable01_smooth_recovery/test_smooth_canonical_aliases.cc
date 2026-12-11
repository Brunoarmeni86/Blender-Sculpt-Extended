/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_canonical_aliases.hh"
#include <cstdlib>
#include <iostream>
using namespace stable01_smooth;
static void check(bool valid) {if (!valid) std::abort();}
int main()
{
  std::vector<std::vector<int>> raw={{0,4},{1},{2,5,6},{3},{4,0},{6,2,5},{5,6,2}};
  auto get=[&](int id,std::vector<int> &v){v=raw[id];return true;};
  CanonicalAliases a(7,7);
  int c=-1;
  check(a.resolve(4,get,c)&&c==0&&a.members(c)==std::vector<int>({0,4}));
  check(a.resolve(0,get,c)&&c==0&&a.raw_count()==2);
  check(a.resolve(6,get,c)&&c==2&&a.members(c)==std::vector<int>({2,5,6}));
  check(a.resolve(1,get,c)&&c==1);
  check(a.resolve(3,get,c)&&c==3&&a.raw_count()==7);
  check(!a.resolve(7,get,c));
  CanonicalAliases limited(7,2);
  check(!limited.resolve(2,get,c)&&limited.raw_count()==0);
  raw[5]={5,6};
  CanonicalAliases asymmetric(7,7);
  check(!asymmetric.resolve(2,get,c)&&asymmetric.raw_count()==0);
  raw[5]={2,5,5,6};
  check(!asymmetric.resolve(2,get,c));
  raw[5]={2,5,6,7};
  check(!asymmetric.resolve(2,get,c));
  std::cout<<"STABLE01_CANONICAL_ALIASES_OK\n";
}
