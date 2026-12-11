/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_csr.hh"
#include <cstdlib>
#include <iostream>
using stable01_smooth::CsrCache;
static void check(bool valid) {if (!valid) std::abort();}
int main()
{
  CsrCache cache;
  std::vector<CsrCache::Edge> edges={{0,1},{2,0},{1,1},{0,1},{2,3}};
  bool hit=false;
  int observed=0;
  auto prepare=[&](int n) {
    observed=0;
    return cache.prepare(n,edges.size(),[&](size_t i){return edges[i];},
                         [&](const CsrCache::Edge &){++observed;},hit);
  };
  check(prepare(4)&&!hit&&observed==4);
  check(cache.offsets==std::vector<int>({0,3,5,7,8}));
  check(cache.neighbors==std::vector<int>({1,2,1,0,0,0,3,2}));
  const auto *old=cache.neighbors.data();
  check(prepare(4)&&hit&&observed==4&&old==cache.neighbors.data());
  edges[0]={1,3};
  check(prepare(4)&&!hit&&observed==4);
  check(cache.offsets==std::vector<int>({0,2,4,6,8}));
  check(cache.neighbors==std::vector<int>({2,1,3,0,0,3,1,2}));
  edges[0]={3,1}; // orientation change is conservatively a miss
  check(prepare(4)&&!hit);
  edges[0]={4,1};
  check(!prepare(4)&&!hit);
  edges[0]={3,1};
  check(prepare(4)&&hit);
  check(prepare(5)&&!hit&&cache.offsets.back()==8);
  edges.clear();
  check(!prepare(5)&&!hit);
  std::cout<<"STABLE01_HOST_CSR_OK\n";
}
