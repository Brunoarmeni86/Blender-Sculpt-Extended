/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_lifetime_witness.hh"
#include <cstring>
#include <array>

namespace blender::bke::multires_owner {

/* Optional observations of writable acquisition on an actual MeshRuntime.
 * Tokens are process-unique, non-reused across distinct runtime instances.
 * A write attempt invalidates previous observations BEFORE writable access,
 * including COW, allocation or a subsequently failed write. This is NOT a
 * complete content/storage ledger or a synchronization/lifetime mechanism.
 * Uninstrumented writers remain possible; equal observations prove nothing.
 */
inline bool master_generation_probe_enabled()
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_MASTER_GENERATIONS_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

/* Q06K: distinguish no write observation from exhausted observation.
 * Legacy read() intentionally retains its original zero-on-both contract.
 * A snapshot is only a revocation witness, never a generation lease. */
enum class WriteObservationState { Unobserved, Observed, Exhausted };

struct WriteObservation {
  uint64_t token = 0;
  constexpr WriteObservationState state() const
  {
    return token == std::numeric_limits<uint64_t>::max() ? WriteObservationState::Exhausted :
           token ? WriteObservationState::Observed : WriteObservationState::Unobserved;
  }
  constexpr bool usable_private() const { return state() != WriteObservationState::Exhausted; }
  constexpr bool operator==(const WriteObservation &other) const { return token == other.token; }
};

class ObservedWriteEpoch {
  std::atomic<uint64_t> token_{0};

 public:
  ObservedWriteEpoch() = default;
  ObservedWriteEpoch(const ObservedWriteEpoch &) = delete;
  ObservedWriteEpoch &operator=(const ObservedWriteEpoch &) = delete;

  void advance()
  {
    uint64_t next = multires_journal::allocate_lifetime_generation(
        multires_journal::next_lifetime_generation);
    /* Exhaustion permanently invalidates the slot. A delayed older
     * event may never overwrite a later token. */
    if (!next) {
      next = std::numeric_limits<uint64_t>::max();
    }
    uint64_t old = token_.load(std::memory_order_relaxed);
    while (old < next &&
           !token_.compare_exchange_weak(old, next, std::memory_order_release,
                                         std::memory_order_relaxed)) {}
  }

  WriteObservation snapshot() const
  {
    return {token_.load(std::memory_order_acquire)};
  }

  uint64_t read() const
  {
    const auto value = snapshot();
    return value.usable_private() ? value.token : 0;
  }
};

/* A10.5: covered Mask publication observation and deferred tag ticket.
 * The native adapter serializes successful publication and tag submission
 * on the original-owner boundary. Atomic fields avoid data races in shadow
 * observations, but do not synchronize native payload access.
 * A tag request is NOT a consumed-view acknowledgement. No production
 * reuse or writeback authority may depend on this incomplete census. */
inline bool mask_publication_ticket_probe_enabled()
{
  static const bool enabled = [] {
    const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
    const bool disposable = fixture && std::strcmp(fixture, "1") == 0;
    const char *probe = std::getenv("BLENDER_MULTIRES_MASK_DEFERRED_SYNC_AUDIT17");
    return disposable && probe &&
           (std::strcmp(probe, "SYNC") == 0 || std::strcmp(probe, "GEOMETRY") == 0);
  }();
  return enabled;
}

class MaskPublicationTicket {
  std::atomic<uint64_t> committed_{0}, queued_{0};

 public:
  bool publish(uint64_t before, uint64_t after)
  {
    if (!after || after <= before || after == std::numeric_limits<uint64_t>::max()) {
      return false;
    }
    uint64_t old = committed_.load(std::memory_order_relaxed);
    while (old < after) {
      if (committed_.compare_exchange_weak(old, after, std::memory_order_release,
                                           std::memory_order_relaxed)) {
        return true;
      }
    }
    return false;
  }
  uint64_t committed(uint64_t observed) const
  {
    const uint64_t published = committed_.load(std::memory_order_acquire);
    return observed && observed != std::numeric_limits<uint64_t>::max() &&
                   observed == published ? published : 0;
  }
  uint64_t candidate(uint64_t observed) const
  {
    const uint64_t current = committed(observed);
    return current > queued_.load(std::memory_order_acquire) ? current : 0;
  }
  bool note_queued(uint64_t observed, uint64_t ticket)
  {
    if (!ticket || candidate(observed) != ticket) { return false; }
    uint64_t old = queued_.load(std::memory_order_relaxed);
    while (old < ticket) {
      if (queued_.compare_exchange_weak(old, ticket, std::memory_order_release,
                                        std::memory_order_relaxed)) {
        return true;
      }
    }
    return false;
  }
};

struct MasterWriteObservations {
  ObservedWriteEpoch grid_mask, base_mask, layout, displacement, layer_payload;
  ObservedWriteEpoch colors, face_sets, visibility;
  MaskPublicationTicket mask_publication_ticket;

  /* Same ordering as ProtectedPayload in the local receipt. These are
   * observations only, not a coherent snapshot or committed revisions. */
  std::array<uint64_t,8> observed_tokens() const
  {
    return {layout.read(),grid_mask.read(),base_mask.read(),displacement.read(),
            layer_payload.read(),colors.read(),face_sets.read(),visibility.read()};
  }

  /* Q06K: one observation per slot. Caller must hold the native
   * quiescent boundary; this array is not an atomic multi-slot snapshot.
   * Positions, layout, Mask and Visibility all affect admission. */
  std::array<WriteObservation, 6> correction_observations() const
  {
    return {layout.snapshot(), displacement.snapshot(), layer_payload.snapshot(),
            grid_mask.snapshot(), base_mask.snapshot(), visibility.snapshot()};
  }

  void before_grid_mask_write()
  {
    if (master_generation_probe_enabled() || mask_publication_ticket_probe_enabled()) {
      grid_mask.advance();
    }
  }
  void before_base_mask_write()
  {
    if (master_generation_probe_enabled()) { base_mask.advance(); }
  }
  void before_displacement_write()
  {
    if (master_generation_probe_enabled()) { displacement.advance(); }
  }
  /* Conservative mesh-scoped observation of attached modifier-layer writes.
   * Not a per-modifier or per-layer persistent identity. */
  void before_layer_payload_write()
  {
    if (master_generation_probe_enabled()) { layer_payload.advance(); }
  }
  void before_color_write()
  {
    if (master_generation_probe_enabled()) { colors.advance(); }
  }
  void before_face_set_write()
  {
    if (master_generation_probe_enabled()) { face_sets.advance(); }
  }
  void before_visibility_write()
  {
    if (master_generation_probe_enabled()) { visibility.advance(); }
  }
  void before_layout_change()
  {
    if (!master_generation_probe_enabled() && mask_publication_ticket_probe_enabled()) {
      grid_mask.advance();
    }
    if (master_generation_probe_enabled()) {
      layout.advance();
      grid_mask.advance();
      base_mask.advance();
      displacement.advance();
      layer_payload.advance();
      colors.advance();
      face_sets.advance();
      visibility.advance();
    }
  }
};

}  // namespace blender::bke::multires_owner
