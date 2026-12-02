/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_payload_shadow.hh"

namespace blender::bke::multires_payload {
enum class WriterOutcome { Rejected, Unchanged, Committed, Unknown, Invalid };
inline const char *outcome_name(WriterOutcome outcome)
{
  switch (outcome) {
    case WriterOutcome::Rejected: return "rejected";
    case WriterOutcome::Unchanged: return "unchanged";
    case WriterOutcome::Committed: return "committed";
    case WriterOutcome::Unknown: return "unknown";
    default: return "invalid";
  }
}

/* Serialized original-owner scope, not a transaction or rollback. The caller
 * must mark entry BEFORE writable acquisition (including possible COW), and
 * report the exact axes or unknown effects. A scope cannot authorize caching.
 * A failed or abandoned writable operation revokes all ledger coverage. */
class WriterScope {
  MutationLedger &ledger_;
  Stamp stamp_;
  Axes axes_ = 0;
  bool entered_ = false, finished_ = false, uncertain_ = false;

 public:
  WriterScope(MutationLedger &ledger, Stamp stamp) : ledger_(ledger), stamp_(stamp) {}
  WriterScope(const WriterScope &) = delete;
  WriterScope &operator=(const WriterScope &) = delete;
  ~WriterScope()
  {
    if (entered_ && !finished_) { ledger_.invalidate_unknown(); }
  }
  bool enter()
  {
    if (finished_ || entered_ || !ledger_.current(stamp_)) { return false; }
    entered_ = true;
    return true;
  }
  void note(Axes axes)
  {
    if (finished_) { return; }
    if (!entered_ || !valid_axes(axes)) { uncertain_ = true; return; }
    axes_ |= axes;
  }
  void unknown() { if (!finished_) { uncertain_ = true; } }
  Axes axes() const { return axes_; }
  WriterOutcome finish(bool success)
  {
    if (finished_) { return WriterOutcome::Invalid; }
    finished_ = true;
    if (uncertain_ || (entered_ && (!success || !ledger_.current(stamp_)))) {
      ledger_.invalidate_unknown();
      return WriterOutcome::Unknown;
    }
    if (!ledger_.current(stamp_)) { return WriterOutcome::Invalid; }
    if (!entered_) { return success ? WriterOutcome::Unchanged : WriterOutcome::Rejected; }
    if (!axes_) { return WriterOutcome::Unchanged; }
    return ledger_.record_committed(stamp_, axes_) ?
               WriterOutcome::Committed : WriterOutcome::Unknown;
  }
};
}  // namespace blender::bke::multires_payload
