/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_regional_graph.hh"
#include <cstdlib>
#include <iostream>
using namespace stable01_smooth;
static void check(bool valid) {if (!valid) std::abort();}
static std::vector<int> walk(const RegionalGraph &g,int id,int rings)
{
  std::vector<int> out;
  for (int i=g.offsets[id];i<g.offsets[id+1];++i) {
    const int v=g.neighbors[i];
    out.push_back(g.global[v]);
    if (rings==2) for (int j=g.offsets[v];j<g.offsets[v+1];++j)
      if (g.neighbors[j]!=id) out.push_back(g.global[g.neighbors[j]]);
  }
  return out;
}
int main()
{
  check(interior_support(2,2,7,1));
  check(!interior_support(2,2,7,2));
  check(interior_support(3,3,7,2));
  check(!interior_support(4,3,7,2));
  check(!interior_support(0,3,7,1));
  check(!interior_support(3,3,7,0));
  // Disconnected component, asymmetric raw rows, repeated neighbor paths.
  std::vector<std::vector<int>> rows={{1,2,1},{0,3,4},{0,4},{1,5},{1,2,5},{3,4,6},{5},{8},{7}};
  auto get=[&](int i,std::vector<int> &v){v=rows[i];return true;};
  RegionalGraph g;
  for (int rings:{1,2}) {
    check(build_regional_graph({0,3},9,rings,9,100,get,g));
    check(g.global.size()==size_t(rings==1?5:7));
    check(g.queried_rows==size_t(rings==1?2:5));
    for (int i:g.active) {
      const int id=g.global[i];
      std::vector<int> expected;
      for (int v:rows[id]) {
        expected.push_back(v);
        if (rings==2) for (int w:rows[v]) if(w!=id) expected.push_back(w);
      }
      check(walk(g,i,rings)==expected);
    }
    check(g.global.back()==(rings==1?5:6));
  }
  check(!build_regional_graph({0,3},9,2,6,100,get,g)&&g.global.empty());
  check(!build_regional_graph({0,3},9,2,9,2,get,g)&&g.global.empty());
  check(!build_regional_graph({3,0},9,2,9,100,get,g));
  check(!build_regional_graph({0,0},9,2,9,100,get,g));
  rows[2].push_back(99);
  check(!build_regional_graph({0,3},9,2,9,100,get,g)&&g.global.empty());
  std::cout<<"STABLE01_REGIONAL_READ_FOOTPRINT_OK\n";
}
