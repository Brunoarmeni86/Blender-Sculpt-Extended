/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_xperf_normal_cache.hh"
#include <cassert>
#include <iostream>

using namespace blender::bke::xperf;

int main()
{
  const NormalCacheScope s{1,2,3,4,5}, other{1,2,3,5,5};
  NormalTileBits a{}, b{}, out{};
  a[0] = {0x80000000u, 0x7fc01234u, 0xff800000u};
  b[0] = {1,2,3};
  int w = 0, h = 0;
  NormalTileKey k{0,1,2,2}, edge{1,1,18,18};
  {
    NormalTileCache c;
    assert(!c.bind({},2,33,16,1000000));
    assert(!c.bind(s,2,4,16,1000000));
    assert(!c.bind(s,2,33,16,1));
    assert(!c.bind(s,UINT64_MAX,33,16,UINT64_MAX));
    assert(!c.bind(s,2,33,UINT64_MAX,UINT64_MAX));
    for (int fail : {1,2}) {
      assert(!c.bind(s,2,33,16,1000000,fail));
      assert(c.bytes() == 0);
    }
    assert(c.bind(s,2,33,16,1000000));
    assert(c.bytes() <= 1000000 && c.bytes() > 0);
    assert(!c.put(s,k,16,16,a));
    assert(!c.advance(other,0,1));
    assert(c.advance(s,0,1));
    assert(c.advance(s,1,1));
    assert(!c.advance(s,0,1));
    assert(!c.put(s,k,15,16,a));
    assert(!c.put(s,{0,1,3,2},16,16,a));
    assert(!c.put(s,{0,1,0,2},16,16,a));
    assert(!c.put(s,{0,1,INT32_MAX,2},16,16,a));
    assert(!c.put(s,{2,1,2,2},16,16,a));
    assert(c.put(s,k,16,16,a));
    assert(c.put(s,k,16,16,a));
    assert(!c.put(s,k,16,16,b));
    assert(c.get(s,k,w,h,out) && w == 16 && h == 16 && out == a);
    assert(!c.get(other,k,w,h,out));
    assert(c.put(s,edge,13,13,b));
    assert(c.get(s,edge,w,h,out) && w == 13 && h == 13 && out == b);
    assert(c.get(s,k,w,h,out) && out == a);
    assert(c.advance(s,0,2));
    assert(!c.get(s,k,w,h,out));
    assert(!c.put(s,k,16,16,a));
    assert(c.get(s,edge,w,h,out) && out == b);
    k.revision = 2;
    assert(c.put(s,k,16,16,b));
    assert(c.get(s,k,w,h,out) && out == b);
    assert(c.advance(s,0,UINT64_MAX));
    assert(!c.advance(s,0,0));
    assert(!c.advance(s,0,2));
    c.retire();
    assert(c.bytes() == 0);
    assert(!c.get(s,edge,w,h,out));
    assert(!c.advance(s,1,2));
    assert(!c.bind(s,2,33,16,1000000));
  }
  {
    NormalTileCache c;
    k.revision = 1;
    assert(c.bind(s,2,33,1,100000));
    assert(c.advance(s,0,1) && c.advance(s,1,1));
    assert(c.put(s,k,16,16,a));
    assert(c.put(s,edge,13,13,b));
    assert(!c.get(s,k,w,h,out));
    assert(c.get(s,edge,w,h,out) && out == b);
    assert(c.put(s,k,16,16,a));
    assert(!c.get(s,edge,w,h,out));
    assert(c.get(s,k,w,h,out) && out == a);
  }
  std::cout << "PASS bounded cache, scope/producer, immutable tile, revision, "
               "independent invalidation, collision, partial tile, budget and retirement\n";
}
