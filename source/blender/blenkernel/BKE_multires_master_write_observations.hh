/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_lifetime_witness.hh"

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

  uint64_t read() const
  {
    const uint64_t token = token_.load(std::memory_order_acquire);
    return token == std::numeric_limits<uint64_t>::max() ? 0 : token;
  }
};

struct MasterWriteObservations {
  ObservedWriteEpoch grid_mask, base_mask, layout, displacement, layer_payload;
  ObservedWriteEpoch colors, face_sets, visibility;

  void before_grid_mask_write()
  {
    if (master_generation_probe_enabled()) { grid_mask.advance(); }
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
