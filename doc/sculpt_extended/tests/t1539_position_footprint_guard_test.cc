/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_position_footprint_guard.hh"
#include "BKE_multires_sparse_prewrite.hh"
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
int main()
{
  using F=FootprintMerge;
  auto decide=[](int64_t g,int64_t s,int64_t n,bool invalid=false) {
    return position_footprint_merge(4,100,25,g,s,n,invalid);
  };
  check(decide(0,0,0)==F::Initialize);
  check(decide(4,100,0)==F::Append);
  check(decide(4,100,2)==F::Append);
  check(decide(0,100,0)==F::PreserveInvalid);
  check(decide(4,0,0)==F::PreserveInvalid);
  check(decide(3,100,0)==F::PreserveInvalid);
  check(decide(4,99,0)==F::PreserveInvalid);
  check(decide(0,100,1)==F::PreserveInvalid);
  check(decide(4,0,1)==F::PreserveInvalid);
  check(decide(4,100,2,true)==F::PreserveInvalid);
  check(decide(4,100,5)==F::PreserveInvalid);
  check(position_footprint_merge(4,99,25,4,99,0,false)==F::PreserveInvalid);
  check(position_footprint_merge(4,100,0,4,100,0,false)==F::PreserveInvalid);
  check(position_footprint_merge(4,100,25,-1,100,0,false)==F::PreserveInvalid);
  const auto max=std::numeric_limits<int64_t>::max();
  check(position_footprint_merge(max,max,2,0,0,0,false)==F::PreserveInvalid);
  // Model the locked native merge decision with actual sparse original storage.
  // This is not a native fallback/reshape test.
  {
    constexpr Scope scope{1,2,3,7,4,25};
    SparsePrewrite shadow;
    check(shadow.arm_clean(scope));
    PrewritePosition live[25]{};
    live[0][0]=3.0f;
    check(shadow.capture_before(scope,1,live,25)==PrewriteResult::Captured);
    live[0][0]=4.0f;
    std::vector<int> ids{1};
    std::vector<bool> flags{false,true,false,false};
    std::vector<bool> samples(101,false); // stale nonempty dimension
    samples[25]=true;
    const auto old_ids=ids;
    const auto old_flags=flags;
    const auto old_samples=samples;
    const auto captured=shadow.captured_count();
    bool invalid=false;
    const auto merge=[&] {
      const auto route=position_footprint_merge(
          4,100,25,flags.size(),samples.size(),ids.size(),invalid);
      if (route==F::PreserveInvalid) {
        invalid=true;
        shadow.unknown_before_write();
        return false;
      }
      ids.push_back(2);
      return true;
    };
    check(!merge() && invalid);
    check(ids==old_ids && flags==old_flags && samples==old_samples);
    check(shadow.state()==PrewriteState::Invalid && shadow.captured_count()==captured &&
          shadow.original(1)[0][0]==3.0f);
    check(!merge() && ids==old_ids && flags==old_flags && samples==old_samples);
    // Model a successful conservative boundary; failed publication never clears.
    shadow.retire_after_verified_boundary();
    ids.clear();flags.clear();samples.clear();invalid=false;
    check(position_footprint_merge(4,100,25,flags.size(),samples.size(),ids.size(),invalid)
          ==F::Initialize);
  }
  std::puts("T1539_POSITION_FOOTPRINT_GUARD_PASS cases=16");
}
