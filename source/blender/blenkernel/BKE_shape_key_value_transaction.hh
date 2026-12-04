/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>

namespace blender::bke::shape_key_value_transaction {
enum class Outcome { Refused, Unchanged, Local, Global };

/* Caller resolves all native owners. Local false must mean no coordinate
 * publication. Never retire the previous view with prospective controls. */
template<typename Commit, typename Local, typename Retire>
Outcome apply(float &current, float target, bool sculpt, Commit commit, Local local, Retire retire)
{
  if (!std::isfinite(current) || !std::isfinite(target)) {
    return Outcome::Refused;
  }
  const float old = current;
  if (old == target) {
    return Outcome::Unchanged;
  }
  if (!sculpt) {
    current = target;
    return Outcome::Global;
  }
  if (!commit()) {
    return Outcome::Refused;
  }
  current = target;
  if (local()) {
    return Outcome::Local;
  }
  current = old;
  if (!retire()) {
    return Outcome::Refused;
  }
  current = target;
  return Outcome::Global;
}
}  // namespace blender::bke::shape_key_value_transaction
