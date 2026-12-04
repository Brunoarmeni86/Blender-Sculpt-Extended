/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <mutex>
#include <cstring>
#include <string>
#include "BKE_multires_region_transaction.hh"

namespace blender::bke::multires_journal {

/* Some native environment readers reuse a single static return buffer
 * (BLI_getenv on Windows/MSVC). Consume every scalar immediately and copy
 * any string whose lifetime extends beyond the read. This handles sequential
 * reads, not concurrent access to that legacy buffer. */
struct RecoveryFaultSelection {
  bool requested = false;
  bool fatal = false;
  bool rebind = false;
};

template<typename Read> RecoveryFaultSelection select_recovery_fault(
    const Read &read, bool extended_verify)
{
  const auto is = [&](const char *name, const char *expected) {
    const char *v = read(name);
    return v && std::strcmp(v, expected) == 0;
  };
  const char *fault = read("BLENDER_MULTIRES_PUBLICATION_FAULT_T1538");
  const bool after_install = fault && std::strcmp(fault, "after_install") == 0;
  const bool after_restore = fault && std::strcmp(fault, "after_restore_verify") == 0;
  const bool audit = is("BLENDER_MULTIRES_SURFACE_AUDIT03", "1");
  const bool fixture = is("BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539", "1");
  const bool fatal = extended_verify && after_restore && audit && fixture;
  return {after_restore, fatal, extended_verify && (after_install || fatal)};
}

template<typename Read> std::string recovery_directory(const Read &read)
{
  const char *path = read("BLENDER_MULTIRES_RECOVERY_DIR_T1539");
  return path ? std::string(path) : std::string();
}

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

/* Immutable first-failure evidence, retained independently of native view
 * destruction. Metadata is observational and is NOT a persistent identity.
 * Keep first failure only: later fatal events are quarantined independently
 * but cannot grow the evidence budget or replace the first record. */
struct RecoveryEvidenceIdentity {
  uint64_t object_uid = 0, mesh_uid = 0, owner_epoch = 0, view_epoch = 0, window = 0;
  int modifier_uid = 0;
  int64_t storage_revision_before = 0, storage_revision_acquired = 0;
  uint64_t coarse_digest = 0, settings_digest = 0, proof_flags = 0;
};

class PublicationRecoveryEvidenceStore {
  mutable std::mutex mutex_;
  RecoveryEvidenceIdentity identity_;
  RegionRecoveryEvidence evidence_;
  bool occupied_ = false;

 public:
  bool retain(RecoveryEvidenceIdentity identity, RegionRecoveryEvidence &&evidence)
  {
    std::lock_guard lock(mutex_);
    if (occupied_ || !identity.mesh_uid || !identity.owner_epoch || !identity.view_epoch ||
        !identity.window || !evidence.valid()) {
      return false;
    }
    identity_ = identity;
    evidence_ = std::move(evidence);
    occupied_ = true;
    return true;
  }

  /* Read-only inspection; caller must not re-enter store or retain references.
   * No live Blender resources are accessed while this mutex is held. */
  template<typename Inspect> bool inspect(const Inspect &inspect) const
  {
    std::lock_guard lock(mutex_);
    if (!occupied_) {
      return false;
    }
    inspect(identity_, evidence_);
    return true;
  }
};

/* Only the native BKE entrypoints access the process instance. Unit tests
 * construct independent registries. No reset during a Blender process. */
}  // namespace blender::bke::multires_journal
