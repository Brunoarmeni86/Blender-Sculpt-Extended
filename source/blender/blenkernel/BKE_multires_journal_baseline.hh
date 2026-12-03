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

/* This diagnostic must be configured before process launch. It adds a
 * bounded bitmap to the independent baseline, never to the writer journal. */
inline bool seam_trace_enabled()
{
  static const bool enabled = []() {
    const char *v = std::getenv("BLENDER_MULTIRES_JOURNAL_SEAMS_T153");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

inline constexpr uint64_t seam_trace_budget = uint64_t(4) * 1024 * 1024;
inline std::atomic<bool> baseline_reserved{false};

enum class CaptureStatus : uint8_t { Captured, InvalidLayout, Budget, Busy, AllocationFailed };

class Baseline {
 public:
  using Position = std::array<float, 3>;
  static_assert(sizeof(Position) == 3 * sizeof(float));

 private:
  Scope scope_{};
  uint64_t count_ = 0;
  bool finite_validated_ = false;
  std::unique_ptr<Position[]> positions_;
  std::unique_ptr<uint64_t[]> seam_writes_;
  std::atomic<bool> seam_trace_active_{false};
  uint64_t seam_write_events_ = 0;
  uint64_t seam_mask_events_ = 0;

 public:
  Baseline() = default;
  Baseline(const Baseline &) = delete;
  Baseline &operator=(const Baseline &) = delete;
  ~Baseline() { retire(); }

  bool active() const { return bool(positions_); }
  const Scope &scope() const { return scope_; }
  uint64_t count() const { return count_; }
  const Position &position(uint64_t index) const { return positions_[index]; }
  /* The caller must pass the same contiguous, tightly packed 3-float grid
   * layout. Equal bytes inherit the finite proof from the immutable capture. */
  bool finite_grid_equal(int grid, const void *live, size_t bytes) const
  {
    return active() && finite_validated_ && grid >= 0 && grid < scope_.grids && live &&
           bytes == size_t(scope_.area) * sizeof(Position) &&
           std::memcmp(positions_.get() + uint64_t(grid) * scope_.area, live, bytes) == 0;
  }
  /* Fast check for writers that must not take a lock on detached CCGs.
   * Availability and the bitmap itself are read only under the mutex. */
  bool seam_trace_active() const
  {
    return seam_trace_active_.load(std::memory_order_acquire);
  }
  bool seam_trace_available() const { return bool(seam_writes_); }
  bool seam_written(uint64_t i) const
  {
    return seam_writes_ && i < count_ &&
           (seam_writes_[i / 64] & (uint64_t(1) << (i % 64)));
  }
  uint64_t seam_write_events() const { return seam_write_events_; }
  uint64_t seam_mask_events() const { return seam_mask_events_; }

  /* Caller holds the CCG journal mutex, and supplies a bitwise write result
   * from the actual destination slot. This does not claim exclusive cause. */
  void note_seam_write(uint64_t i, bool position_changed, bool mask_changed)
  {
    if (!seam_writes_ || i >= count_) {
      return;
    }
    if (position_changed) {
      seam_writes_[i / 64] |= uint64_t(1) << (i % 64);
      ++seam_write_events_;
    }
    seam_mask_events_ += mask_changed;
  }

  void retire()
  {
    seam_trace_active_.store(false, std::memory_order_release);
    seam_writes_.reset();
    if (positions_) {
      positions_.reset();
      baseline_reserved.store(false, std::memory_order_release);
    }
    seam_write_events_ = seam_mask_events_ = 0;
    scope_ = {};
    count_ = 0;
    finite_validated_ = false;
  }

  template<typename Read>
  CaptureStatus capture(const Scope &scope, uint64_t count, const Read &read,
                        bool trace_seams = false, bool validate_finite = false)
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
    finite_validated_ = validate_finite;
    for (uint64_t i = 0; i < count; ++i) {
      const auto &p = read(i);
      for (int axis = 0; axis < 3; ++axis) {
        const float component = p[axis];
        std::memcpy(&positions_[i][axis], &component, sizeof(float));
        if (validate_finite && !std::isfinite(component)) {
          finite_validated_ = false;
        }
      }
    }
    scope_ = scope;
    count_ = count;
    if (trace_seams) {
      const uint64_t words = count / 64 + uint64_t(count % 64 != 0);
      if (words <= seam_trace_budget / sizeof(uint64_t)) {
        seam_writes_.reset(new (std::nothrow) uint64_t[words]());
        seam_trace_active_.store(bool(seam_writes_), std::memory_order_release);
      }
    }
    return CaptureStatus::Captured;
  }
};

}  // namespace blender::bke::multires_journal
