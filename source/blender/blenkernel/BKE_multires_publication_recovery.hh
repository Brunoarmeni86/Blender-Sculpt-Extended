/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <mutex>

namespace blender::bke::multires_journal {

/* D4.4B1: monotonic quarantine within one live SculptSession. This state
 * must not be cleared by a view rebind, PBVH rebuild, successful unrelated
 * operation, or an environment flag change. It is not persistent DNA,
 * a recovery snapshot, or a lifetime pin. Destruction of the session is
 * not proof of recovery. No reset API until verified recovery exists.
 */
class PublicationRecoveryLatch {
  std::atomic<bool> required_{false};

 public:
  bool required() const { return required_.load(std::memory_order_acquire); }
  void require_recovery() { required_.store(true, std::memory_order_release); }
};

/* A failed native-base rollback compromises Mesh-owned MDisps shared by
 * all object users. Use the original mesh session UID, not an address.
 * Fixed-capacity/no dynamic allocation in the fatal path. Unknown identity
 * or exhaustion fail closed globally. The process-level serialization
 * quarantine intentionally survives ID remap, duplicate and Undo decode:
 * a new ID is not independent proof that its copied bytes are sound.
 */
class PublicationRecoveryRegistry {
  std::atomic<bool> any_{false};
  mutable std::mutex mutex_;
  std::array<uint64_t, 64> meshes_{};
  bool all_ = false;

 public:
  bool serialization_blocked() const
  {
    return any_.load(std::memory_order_acquire);
  }

  void require_recovery(uint64_t mesh_uid)
  {
    std::lock_guard lock(mutex_);
    if (!mesh_uid) {
      all_ = true;
    }
    else if (!all_) {
      bool recorded = false;
      for (uint64_t &uid : meshes_) {
        if (uid == mesh_uid || uid == 0) {
          uid = mesh_uid;
          recorded = true;
          break;
        }
      }
      if (!recorded) {
        all_ = true;
      }
    }
    any_.store(true, std::memory_order_release);
  }

  bool required(uint64_t mesh_uid) const
  {
    if (!serialization_blocked()) {
      return false;
    }
    std::lock_guard lock(mutex_);
    if (all_ || !mesh_uid) {
      return true;
    }
    for (const uint64_t uid : meshes_) {
      if (uid == mesh_uid) {
        return true;
      }
    }
    return false;
  }
};

/* Only the native BKE entrypoints access the process instance. Unit tests
 * construct independent registries. No reset during a Blender process. */
}  // namespace blender::bke::multires_journal
