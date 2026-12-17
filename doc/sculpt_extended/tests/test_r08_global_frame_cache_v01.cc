/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_global_frame_cache_v01.hh"

#include <cassert>
#include <climits>
#include <iostream>

using namespace blender::bke::multires_global_frame_v01;
int main()
{
  Revision rev;
  assert(!rev.ready);
  rev.refined();
  assert(!rev.ready);
  rev.invalidate();
  rev.refined();
  assert(rev.ready && rev.epoch == 1);
  rev.invalidate();
  assert(!rev.ready && rev.epoch == 2);
  rev.epoch = UINT64_MAX - 1;
  rev.invalidate();
  rev.refined();
  assert(!rev.ready && rev.epoch == UINT64_MAX);
  rev.invalidate();
  assert(rev.epoch == UINT64_MAX);

  int owner = 0, evaluator = 0, other = 0;
  Key key{&owner, &evaluator, 2, 1, 3, 10};
  const size_t cost = 9 * sizeof(Frame) + sizeof(GridIdentity);
  assert(capacity(key, sizeof(Cache) + cost - 1, sizeof(Cache)) == 0);
  assert(capacity(key, sizeof(Cache) + cost, sizeof(Cache)) == 1);
  assert(capacity(key, sizeof(Cache) + 99 * cost, sizeof(Cache)) == 10);
  assert(capacity(key, 0, sizeof(Cache)) == 0);
  Key invalid = key;
  invalid.side = INT_MAX;
  assert(capacity(invalid, shadow_budget, sizeof(Cache)) == 0);
  invalid = key;
  invalid.owner = nullptr;
  assert(capacity(invalid, shadow_budget, sizeof(Cache)) == 0);
  invalid = key;
  invalid.epoch = UINT64_MAX;
  assert(capacity(invalid, shadow_budget, sizeof(Cache)) == 0);
  invalid = key;
  invalid.evaluator = &other;
  assert(!(invalid == key));
  invalid = key;
  invalid.epoch++;
  assert(!(invalid == key));
  invalid = key;
  invalid.side++;
  assert(!(invalid == key));
  invalid = key;
  invalid.owner = &other;
  assert(!(invalid == key));
  assert(reserved_bytes.load() == 0);
  {
    auto cache = Cache::create(key);
    assert(cache && cache->covered == 10 && cache->area() == 9);
    assert(cache->bytes() == reserved_bytes.load());
    GridIdentity a{4, 1, 25, true}, b{4, 2, 25, true};
    cache->identity(0) = a;
    assert(cache->identity(0) == a && !(cache->identity(0) == b));
    Frame payload{};
    payload[11] = 2.5f;
    cache->frame(9, 8) = payload;
    assert(cache->frame(9, 8) == payload);
    std::shared_ptr<const Cache> view = cache;
    cache.reset();
    assert(view->frame(9, 8)[11] == 2.5f && reserved_bytes.load() > 0);
  }
  assert(reserved_bytes.load() == 0);
  {
    Key large{&owner, &evaluator, 2, 5, 33, INT_MAX};
    auto first = Cache::create(large);
    assert(first && first->covered < size_t(large.grids));
    auto second = Cache::create(large);
    assert(!second);
    assert(reserved_bytes.load() <= shadow_budget);
  }
  assert(reserved_bytes.load() == 0);
  std::cout << "R08 global frame policy: PASS (revision, identity, overflow, coverage, ownership, budget)\n";
}
