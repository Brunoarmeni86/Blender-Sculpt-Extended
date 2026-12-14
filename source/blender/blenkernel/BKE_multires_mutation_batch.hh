/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <utility>

namespace blender::bke::multires_journal {

/* D4.1: standalone batch lifetime reference. The native adapter must pin
 * actual owner, CCG, PBVH and buffers independently and acquire BEFORE
 * obtaining mutable spans. The IDs are caller-proven generations, not
 * addresses. This object alone neither pins Blender data nor grants authority.
 * One outer mutation batch per owner; its worker copies share the reservation.
 * No lock is held for the duration of a task or across a callback.
 * Busy never waits for a batch to drain (short state mutex only).
 */
inline bool native_batch_probe_enabled()
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

inline bool native_batch_injection_enabled()
{
  const char *v = std::getenv("BLENDER_MULTIRES_MUTATION_BATCH_INJECT_T1539");
  return native_batch_probe_enabled() && v && v[0] == '1' && v[1] == '\0';
}

/* Separate opt-in: the established stroke pair uses its existing strict
 * event schema. Filter modal events require a distinct native campaign. */
inline bool native_filter_batch_probe_enabled()
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_FILTER_BATCH_PROBE_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return native_batch_probe_enabled() && enabled;
}

/* Distinct from brush and mesh-filter campaigns. */
inline bool native_cloth_batch_probe_enabled()
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_CLOTH_BATCH_PROBE_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return native_batch_probe_enabled() && enabled;
}

/* This diagnostic stream is independent of Blender and Python stdout.
 * The footer is written only on normal teardown of a healthy stream. */
class NativeBatchTrace {
  std::mutex mutex_;
  std::FILE *file_ = nullptr;
  uint64_t records_ = 0;
  bool failed_ = false;

  void fail()
  {
    if (!failed_) {
      std::fputs("T1539 D4 sidecar write failed\n", stderr);
      failed_ = true;
    }
  }

 public:
  explicit NativeBatchTrace(const char *path)
  {
    if (path && path[0]) {
      file_ = std::fopen(path, "wb");
    }
    if (!file_) {
      fail();
    }
  }

  ~NativeBatchTrace()
  {
    if (file_) {
      if (!failed_ &&
          (std::fprintf(file_, "END,%" PRIu64 "\n", records_) < 0 ||
           std::fflush(file_) != 0))
      {
        fail();
      }
      if (std::fclose(file_) != 0) {
        fail();
      }
    }
  }

  void record(const char *phase, bool refused)
  {
    std::lock_guard lock(mutex_);
    ++records_;
    if (!failed_ &&
        (std::fprintf(file_, "D4,%" PRIu64 ",%s,%d,0\n", records_, phase, int(refused)) < 0 ||
         std::fflush(file_) != 0))
    {
      fail();
    }
  }
};

inline void native_batch_record(const char *phase, bool refused)
{
  static NativeBatchTrace trace(std::getenv("BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"));
  trace.record(phase, refused);
}

struct MutationBinding {
  uint64_t generation = 0, owner = 0, view = 0, layout = 0, storage = 0;
  bool valid() const
  {
    return generation && owner && view && layout && storage;
  }
  bool operator==(const MutationBinding &b) const
  {
    return generation == b.generation && owner == b.owner && view == b.view &&
           layout == b.layout && storage == b.storage;
  }
};

class MutationBatchGate {
  enum class Mode { Idle, Batch, Exclusive, Read };
  struct State {
    std::mutex mutex;
    MutationBinding binding;
    Mode mode = Mode::Idle;
  };
  struct Reservation {
    std::shared_ptr<State> state;
    const MutationBinding initial;
    explicit Reservation(std::shared_ptr<State> s, MutationBinding b)
        : state(std::move(s)), initial(b)
    {}
    ~Reservation()
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      state->mode = Mode::Idle;
    }
  };
  const std::shared_ptr<State> state_ = std::make_shared<State>();

 public:
  /* Copy into joined worker tasks; retain outer token through journal,
   * dirty flags, seams and PBVH completion. Last copy releases exclusion.
   * Do not concurrently mutate the same handle. No borrowed data in token.
   */
  class Batch {
    friend class MutationBatchGate;
    std::shared_ptr<Reservation> lease_;
    explicit Batch(std::shared_ptr<Reservation> lease) : lease_(std::move(lease)) {}
   public:
    Batch() = default;
    explicit operator bool() const { return bool(lease_); }
    bool matches(const MutationBinding &b) const
    {
      return lease_ && b.valid() && lease_->initial == b;
    }
  };

  /* F22-H1: one bound outer read group, copied into joined workers.
   * Shares the existing gate state, not a second synchronization domain.
   * It excludes instrumented writes and retirement but owns NO Blender
   * allocation. Native caller must independently pin all backing data and
   * certify complete writer participation before any cache admission. */
  class Read {
    friend class MutationBatchGate;
    std::shared_ptr<Reservation> lease_;
    explicit Read(std::shared_ptr<Reservation> lease) : lease_(std::move(lease)) {}
   public:
    Read() = default;
    explicit operator bool() const { return bool(lease_); }
    bool matches(const MutationBinding &b) const
    {
      return lease_ && b.valid() && lease_->initial == b;
    }
  };

  /* Noncopyable capability for compare/prepare/commit/rebind/retire.
   * Keep it until rollback or confirmed boundary is complete. A refusal
   * does not advance binding. Native publication remains the caller's job.
   */
  class Exclusive {
    friend class MutationBatchGate;
    std::shared_ptr<State> state_;
    explicit Exclusive(const std::shared_ptr<State> &state) noexcept : state_(state) {}

    void release() noexcept
    {
      auto state = std::move(state_);
      if (state) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->mode = Mode::Idle;
      }
    }

   public:
    Exclusive() = default;
    Exclusive(const Exclusive &) = delete;
    Exclusive &operator=(const Exclusive &) = delete;
    Exclusive(Exclusive &&) noexcept = default;
    Exclusive &operator=(Exclusive &&other) noexcept
    {
      if (this != &other) {
        release();
        state_ = std::move(other.state_);
      }
      return *this;
    }
    ~Exclusive() { release(); }
    explicit operator bool() const { return bool(state_); }

    bool rebind(const MutationBinding &next)
    {
      if (!state_ || !next.valid()) {
        return false;
      }
      State &s = *state_;
      std::lock_guard<std::mutex> lock(s.mutex);
      if (next.generation <= s.binding.generation) {
        return false;
      }
      s.binding = next;
      return true;
    }
  };

  MutationBatchGate() = default;
  MutationBatchGate(const MutationBatchGate &) = delete;
  MutationBatchGate &operator=(const MutationBatchGate &) = delete;

  /* One observation of all modes, including bound readers. This is
   * not a reservation: the native main-thread entry caller still owns
   * serialization and must hold its actual writer scope when required. */
  bool idle() const
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Idle;
  }

  /* Diagnostic observation, not an admission reservation. */
  bool batch_active() const
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Batch;
  }

  /* Diagnostic only: a separate observation of exclusive writer activity.
   * Keep batch_active() semantics unchanged for the existing brush traces. */
  bool exclusive_active() const
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Exclusive;
  }

  /* F22-H2: identity equality is insufficient: a reservation from another
   * gate with identical numeric binding cannot protect this gate's data.
   * Callers retain the supplied token through the complete operation. */
  bool owns_read(const Read &token, const MutationBinding &expected) const
  {
    if (!token.lease_ || token.lease_->state != state_ || !token.matches(expected)) {
      return false;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Read && state_->binding == expected;
  }

  bool owns_exclusive(const Exclusive &token, const MutationBinding &expected) const
  {
    if (token.state_ != state_ || !expected.valid()) {
      return false;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Exclusive && state_->binding == expected;
  }

  /* Diagnostic capability identity; a surviving reservation cannot
   * authorize a replacement session with the same numeric binding. */
  bool owns_unbound_exclusive(const Exclusive &token) const
  {
    if (token.state_ != state_) return false;
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->mode == Mode::Exclusive && state_->binding == MutationBinding{};
  }

  /* No unbound read mode or implicit upgrade. A caller that cannot prove
   * binding identities must continue using the existing dense read path. */
  Read try_read(const MutationBinding &expected)
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!expected.valid() || !(state_->binding == expected) ||
        state_->mode != Mode::Idle) {
      return {};
    }
    auto lease = std::make_shared<Reservation>(state_, expected);
    state_->mode = Mode::Read;
    return Read(std::move(lease));
  }

  Batch try_begin(const MutationBinding &expected)
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!expected.valid() || !(state_->binding == expected) ||
        state_->mode != Mode::Idle) {
      return {};
    }
    auto lease = std::make_shared<Reservation>(state_, expected);
    state_->mode = Mode::Batch;
    return Batch(std::move(lease));
  }

  /* D4.2A native diagnostic only: reserve an unbound session's gate without
   * inventing layout/storage generations. An unbound token never matches a
   * real binding; do not use it as identity, lifetime or sparse proof.
   * Must not coexist with authoritative binding use on the same gate.
   */
  Batch try_begin_unbound_probe()
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!(state_->binding == MutationBinding{}) || state_->mode != Mode::Idle) {
      return {};
    }
    auto lease = std::make_shared<Reservation>(state_, MutationBinding{});
    state_->mode = Mode::Batch;
    return Batch(std::move(lease));
  }

  /* An all-zero expected binding is accepted only before initial bind.
   * No blocking upgrade. Nested workers must inherit a batch token instead.
   * Exclusive owns the existing state directly and requires no allocation.
   */
  Exclusive try_exclusive(const MutationBinding &expected)
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!(state_->binding == expected) || state_->mode != Mode::Idle) {
      return {};
    }
    state_->mode = Mode::Exclusive;
    return Exclusive(state_);
  }
};

/* D4.3A: one exclusive diagnostic reservation per outer boundary. A null
 * gate is the disabled/no-session path. Inner implementation functions
 * must inherit the outer reservation, not reacquire it. This does not pin
 * the native session or evaluated mesh, nor authorize sparse publication.
 */
class UnboundNativeBoundary {
  MutationBatchGate::Exclusive exclusive_;
  const bool admitted_;

 public:
  explicit UnboundNativeBoundary(MutationBatchGate *gate)
      : exclusive_(gate ? gate->try_exclusive({}) : MutationBatchGate::Exclusive{}),
        admitted_(!gate || bool(exclusive_))
  {}
  UnboundNativeBoundary(const UnboundNativeBoundary &) = delete;
  UnboundNativeBoundary &operator=(const UnboundNativeBoundary &) = delete;
  explicit operator bool() const { return admitted_; }

  /* Null/disabled admission is not a capability to write an original. */
  bool owns_unbound(const MutationBatchGate &gate) const
  {
    return admitted_ && gate.owns_unbound_exclusive(exclusive_);
  }
};

}  // namespace blender::bke::multires_journal
