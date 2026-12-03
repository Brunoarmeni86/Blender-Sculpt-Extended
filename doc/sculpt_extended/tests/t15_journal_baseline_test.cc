/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_journal_baseline.hh"

#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_journal;
using Position = Baseline::Position;

static const Scope scope{1, 2, 3, 7, 2, 2};
static const Position zero{0.0f, 0.0f, 0.0f};

int main()
{
  {
    Baseline value;
    assert(!value.active() && value.count() == 0);
    assert(value.capture(scope, 4, [](uint64_t) { return zero; }) == CaptureStatus::Captured);
    assert(value.active() && value.scope() == scope && value.count() == 4);
    value.retire();
    assert(!value.active() && !baseline_reserved.load());
    value.retire();
  }
  {
    Baseline value;
    auto read = [](uint64_t i) { return Position{float(i), -0.0f, 0.0f}; };
    assert(value.capture(scope, 4, read) == CaptureStatus::Captured);
    assert(value.position(3)[0] == 3.0f && std::signbit(value.position(3)[1]));
  }
  {
    Baseline first, second;
    auto read = [](uint64_t) { return zero; };
    assert(first.capture(scope, 4, read) == CaptureStatus::Captured);
    assert(second.capture(scope, 4, read) == CaptureStatus::Busy);
    assert(!second.active());
    first.retire();
    assert(second.capture(scope, 4, read) == CaptureStatus::Captured);
  }
  {
    Baseline value;
    auto read = [](uint64_t) { return zero; };
    assert(value.capture(scope, 3, read) == CaptureStatus::InvalidLayout);
    assert(!baseline_reserved.load());
    Scope invalid = scope;
    invalid.view = 0;
    assert(value.capture(invalid, 4, read) == CaptureStatus::InvalidLayout);
    assert(!value.active());
  }
  {
    Baseline value;
    const Scope oversized{1, 2, 3, 8, 6144, 16641};
    auto read = [](uint64_t) { assert(false); return zero; };
    assert(value.capture(oversized, uint64_t(6144) * 16641, read) == CaptureStatus::Budget);
    assert(!baseline_reserved.load());
  }
  {
    Baseline value;
    auto read = [](uint64_t) { return zero; };
    assert(value.capture(scope, 4, read) == CaptureStatus::Captured);
    Scope next = scope;
    next.publication++;
    assert(value.capture(next, 4, read) == CaptureStatus::Captured);
    assert(value.scope() == next);
    assert(value.capture(next, 0, read) == CaptureStatus::InvalidLayout);
    assert(!value.active() && !baseline_reserved.load());
  }
  {
    Baseline value;
    std::array<Position, 4> live{};
    assert(value.capture(scope, live.size(),
                         [&](uint64_t i) { return live[i]; }) == CaptureStatus::Captured);
    live[2][0] = 2.0f;
    const auto r = compare_coverage(
        value.scope(), scope, value.count(), live.size(),
        [&](uint64_t i) -> const Position & { return value.position(i); },
        [&](uint64_t i) -> const Position & { return live[i]; },
        [](int) { return false; }, [](int) { return true; },
        [](uint64_t) { return false; }, true);
    assert(r.status == CompareStatus::Mismatch && r.missing_grids == 1 &&
           r.missing_samples == 1 && r.max_distance == 2.0);
  }
  {
    Baseline value;
    auto read = [](uint64_t) { return zero; };
    assert(value.capture(scope, 4, read, true) == CaptureStatus::Captured);
    assert(value.seam_trace_available() && !value.seam_written(2));
    value.note_seam_write(2, true, false);
    value.note_seam_write(2, true, true);
    value.note_seam_write(1, false, true);
    value.note_seam_write(4, true, true);
    assert(value.seam_written(2) && !value.seam_written(1) && !value.seam_written(4));
    assert(value.seam_write_events() == 2 && value.seam_mask_events() == 2);
    Scope next = scope;
    next.publication++;
    assert(value.capture(next, 4, read, true) == CaptureStatus::Captured);
    assert(!value.seam_written(2) && value.seam_write_events() == 0);
    value.retire();
    value.note_seam_write(2, true, true);
    assert(!value.seam_trace_available() && value.seam_mask_events() == 0);
  }
  {
    Baseline value;
    const Scope wide{1, 2, 3, 7, 2, 65};
    assert(value.capture(wide, 130, [](uint64_t) { return zero; }, true) ==
           CaptureStatus::Captured);
    for (uint64_t i : {uint64_t(0), uint64_t(63), uint64_t(64), uint64_t(129)}) {
      value.note_seam_write(i, true, false);
      assert(value.seam_written(i));
    }
    assert(!value.seam_written(65) && value.seam_write_events() == 4);
  }
  assert(!baseline_reserved.load());
  std::puts("T15_JOURNAL_BASELINE_REFERENCE_PASS cases=9");
}
