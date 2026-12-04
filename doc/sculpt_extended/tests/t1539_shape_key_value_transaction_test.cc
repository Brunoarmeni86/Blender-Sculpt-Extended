/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_shape_key_value_transaction.hh"
#include <cassert>
#include <limits>
#include <vector>
using namespace blender::bke::shape_key_value_transaction;
int main()
{
  for (bool sculpt : {false, true}) {
    for (bool commit_ok : {false, true}) {
      for (bool local_ok : {false, true}) {
        for (bool retire_ok : {false, true}) {
          float value = 0.25f;
          std::vector<int> calls;
          auto result = apply(value, 0.75f, sculpt,
                              [&]() { assert(value == 0.25f); calls.push_back(1); return commit_ok; },
                              [&]() { assert(value == 0.75f); calls.push_back(2); return local_ok; },
                              [&]() { assert(value == 0.25f); calls.push_back(3); return retire_ok; });
          if (!sculpt) { assert(result == Outcome::Global && calls.empty()); }
          else if (!commit_ok) { assert(result == Outcome::Refused && calls == std::vector<int>{1}); }
          else if (local_ok) { assert(result == Outcome::Local && (calls == std::vector<int>{1,2})); }
          else { assert(result == (retire_ok ? Outcome::Global : Outcome::Refused) &&
                        (calls == std::vector<int>{1,2,3})); }
          assert(value == (result == Outcome::Refused ? 0.25f : 0.75f));
        }
      }
    }
  }
  float value = 0.25f;
  auto forbidden = []() { assert(false); return false; };
  assert(apply(value, value, true, forbidden, forbidden, forbidden) == Outcome::Unchanged);
  assert(apply(value, std::numeric_limits<float>::quiet_NaN(), true,
               forbidden, forbidden, forbidden) == Outcome::Refused);
  assert(value == 0.25f);
}
