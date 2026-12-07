/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_xperf_normal_band.hh"
#include "BKE_multires_xperf_normal_tile.hh"
#include "BKE_multires_xperf_normal_provider.hh"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <iostream>
#include <random>
#include <vector>

using namespace blender::bke::xperf;
using V = std::array<float, 3>;
static V combine(V a, V b, V c, V d)
{
  V r{};
  for (const V &q : {a, b, c, d}) for (int k = 0; k < 3; ++k) r[k] += q[k];
  for (float &f : r) f *= 0.25f;
  return r;
}

int main()
{
  uint64_t mapped = 0, points = 0, tiles = 0, quad_calls = 0;
  std::mt19937 rng(42);
  for (int s : {1, 2, 3, 4, 5, 6, 9, 17, 18, 33, 65, 129, 257, 513}) {
    NormalBandLayout l;
    assert(l.init(s));
    uint64_t count = 0;
    assert(l.payload_count(2, 64 * 1024 * 1024, count) && count == 2 * l.band);
    assert(!l.payload_count(2, count * sizeof(NormalBits) - 1, count));
    std::vector<NormalBits> dense(l.area), packed(l.band);
    std::vector<uint8_t> seen(l.band);
    for (auto &v : dense) for (auto &f : v) f = rng();
    dense[0] = {0x80000000u, 0x7fc01234u, 0xff800000u};
    assert(l.visit([&](uint64_t x, uint64_t y, uint64_t i) {
      assert(i < l.band);
      packed[i] = dense[y * l.side + x];
    }));
    uint64_t n = 0;
    for (uint64_t y = 0; y < l.side; ++y) for (uint64_t x = 0; x < l.side; ++x) {
      const bool border = x < 2 || y < 2 || x + 2 >= l.side || y + 2 >= l.side;
      uint64_t i = 0;
      assert(l.index(x, y, i) == border);
      if (border) {
        assert(i < l.band && !seen[i]++);
        assert(packed[i] == dense[y * l.side + x]);
        ++n;
      }
      ++mapped;
    }
    assert(n == l.band);
    uint64_t invalid = 0;
    assert(!l.index(l.side, 0, invalid));
    if (s < 5) continue;
    const int q = s - 1;
    std::vector<V> quads(q * q);
    std::vector<uint8_t> visited(s * s);
    for (auto &v : quads) for (float &f : v) f = float(int(rng() % 2001) - 1000) * 0.001f;
    for (int y = 2; y < s - 2; y += 16) for (int x = 2; x < s - 2; x += 16) {
      const int w = std::min(16, s - 2 - x), h = std::min(16, s - 2 - y);
      uint64_t calls = 0;
      assert(normal_tile<V>(s, x, y, w, h,
        [&](int a, int b) {
          assert(a >= 0 && b >= 0 && a < q && b < q);
          ++calls;
          return quads[b * q + a];
        }, combine, [&](int a, int b, V v) {
          assert(!visited[b * s + a]++);
          const V scalar = combine(quads[b*q+a], quads[b*q+a-1],
                                   quads[(b-1)*q+a-1], quads[(b-1)*q+a]);
          assert(std::memcmp(v.data(), scalar.data(), 3*sizeof(float)) == 0);
          ++points;
        }));
      assert(calls == uint64_t((w+1)*(h+1)));
      quad_calls += calls;
      ++tiles;
    }
    for (int y = 0; y < s; ++y) for (int x = 0; x < s; ++x) {
      assert(bool(visited[y*s+x]) == (x >= 2 && y >= 2 && x < s-2 && y < s-2));
    }
  }
  NormalBandLayout l;
  uint64_t count = 0;
  assert(!l.init(0) && !l.init(std::numeric_limits<uint64_t>::max()));
  assert(l.init(257) && l.band == 2040);
  assert(!l.payload_count(std::numeric_limits<uint64_t>::max(),
                          std::numeric_limits<uint64_t>::max(), count));
  assert(l.payload_count(4624, 128 * 1024 * 1024, count));
  assert(count * sizeof(NormalBits) == 113195520);
  auto quad = [](int, int) { assert(false); return V{}; };
  auto emit = [](int, int, V) { assert(false); };
  assert(!normal_tile<V>(4,2,2,1,1,quad,combine,emit));
  assert(!normal_tile<V>(33,1,2,16,16,quad,combine,emit));
  assert(!normal_tile<V>(33,16,2,16,16,quad,combine,emit));
  assert(!normal_tile<V>(33,2,2,17,1,quad,combine,emit));
  {
    constexpr int s = 17;
    std::vector<V> dense(s*s, V{1.0f,2.0f,3.0f}), scratch(s*s);
    dense[0] = {-0.0f, 4.0f, 5.0f};
    const auto read = [&](int x,int y) { return dense[y*s+x]; };
    const auto q = [](int,int) { return V{1.0f,2.0f,3.0f}; };
    const auto write = [&](int x,int y,const V &v) { scratch[y*s+x]=v; };
    NormalProviderEvidence evidence;
    assert(verified_normal_grid<V>(s,read,q,combine,write,evidence));
    assert(evidence.band == 120 && evidence.interior == 169);
    assert(std::memcmp(dense.data(),scratch.data(),dense.size()*sizeof(V))==0);
    dense[2*s+2][1] = -2.0f;
    assert(!verified_normal_grid<V>(s,read,q,combine,write,evidence));
    assert(evidence.changed == 1);
    dense[2*s+2][1] = 2.0f;
    dense[0][0] = std::numeric_limits<float>::quiet_NaN();
    assert(!verified_normal_grid<V>(s,read,q,combine,write,evidence));
    assert(evidence.nonfinite == 1);
    assert(!verified_normal_grid<V>(257,read,q,combine,write,evidence));
  }
  std::cout << "PASS mapped=" << mapped << " tile_points=" << points
            << " tiles=" << tiles << " quad_calls=" << quad_calls << '\n';
}
