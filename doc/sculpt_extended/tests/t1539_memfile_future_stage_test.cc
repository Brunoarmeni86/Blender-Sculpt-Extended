/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BLO_memfile_future_stage.hh"
#include <array>
#include <cstdlib>
#include <cstdio>

using blender::blo::MemFileFutureStage;
struct Chunk { bool is_identical_future; };
static void check(bool b) { if (!b) std::abort(); }
int main()
{
  std::array<Chunk,3> previous{{{true},{false},{true}}};
  {
    MemFileFutureStage<Chunk> s;
    s.match(previous[1]);
    check(previous[0].is_identical_future && !previous[1].is_identical_future);
    s.finalize(previous,false);
    check(previous[0].is_identical_future && !previous[1].is_identical_future &&
          previous[2].is_identical_future);
  }
  {
    MemFileFutureStage<Chunk> s;
    s.match(previous[1]);
    s.match(previous[1]);
    s.finalize(previous,true);
    check(!previous[0].is_identical_future && previous[1].is_identical_future &&
          !previous[2].is_identical_future);
  }
  {
    MemFileFutureStage<Chunk> s;
    s.match(previous[0]);
    // abandoned encode: no finalize.
  }
  check(!previous[0].is_identical_future && previous[1].is_identical_future);
  {
    MemFileFutureStage<Chunk> s;
    s.finalize(previous,true);
    check(!previous[0].is_identical_future && !previous[1].is_identical_future &&
          !previous[2].is_identical_future);
  }
  std::puts("T1539_MEMFILE_FUTURE_STAGE_PASS cases=4");
}
