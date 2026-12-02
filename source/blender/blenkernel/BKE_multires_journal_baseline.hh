/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <new>

#include "BKE_multires_journal_coverage.hh"

/* Opt-in diagnostic payload. Exactly one retained baseline per process,
 * released by the owning CCG or explicit retirement. No publication authority.
 * Caller must serialize access and ensure quiescent coordinate reads. */
namespace blender::bke::multires_journal {

inline bool baseline_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_JOURNAL_BASELINE_T15");
  return runtime_enabled() && value && value[0] == '1' && value[1] == '\0';
}

inline std::atomic<bool> baseline_reserved{false};

enum class CaptureStatus : uint8_t { Captured, InvalidLayout, Budget, Busy, AllocationFailed };

class Baseline {
 public:
  using Position = std::array<float, 3>;
  static_assert(sizeof(Position) == 3 * sizeof(float));

 private:
  Scope scope_{};
  uint64_t count_ = 0;
  std::unique_ptr<Position[]> positions_;

 public:
  Baseline() = default;
  Baseline(const Baseline &) = delete;
  Baseline &operator=(const Baseline &) = delete;
  ~Baseline() { retire(); }

  bool active() const { return bool(positions_); }
  const Scope &scope() const { return scope_; }
  uint64_t count() const { return count_; }
  const Position &position(uint64_t index) const { return positions_[index]; }

  void retire()
  {
    if (positions_) {
      positions_.reset();
      baseline_reserved.store(false, std::memory_order_release);
    }
    scope_ = {};
    count_ = 0;
  }

  template<typename Read>
  CaptureStatus capture(const Scope &scope, uint64_t count, const Read &read)
  {
    retire();
    if (!scope.valid() || count != uint64_t(scope.grids) * uint64_t(scope.area)) {
      return CaptureStatus::InvalidLayout;
    }
    if (!baseline_fits(scope, count, sizeof(Position))) {
      return CaptureStatus::Budget;
    }
    bool expected = false;
    if (!baseline_reserved.compare_exchange_strong(expected, true,
                                                    std::memory_order_acq_rel)) {
      return CaptureStatus::Busy;
    }
    positions_.reset(new (std::nothrow) Position[count]);
    if (!positions_) {
      baseline_reserved.store(false, std::memory_order_release);
      return CaptureStatus::AllocationFailed;
    }
    for (uint64_t i = 0; i < count; ++i) {
      const auto &p = read(i);
      for (int axis = 0; axis < 3; ++axis) {
        const float component = p[axis];
        std::memcpy(&positions_[i][axis], &component, sizeof(float));
      }
    }
    scope_ = scope;
    count_ = count;
    return CaptureStatus::Captured;
  }
};

}  // namespace blender::bke::multires_journal
