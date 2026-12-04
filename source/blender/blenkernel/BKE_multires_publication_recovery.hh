/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <atomic>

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

}  // namespace blender::bke::multires_journal
