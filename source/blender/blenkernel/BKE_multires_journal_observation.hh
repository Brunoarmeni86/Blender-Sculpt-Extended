/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <cstdlib>
#include <limits>

/* T15: pure observational contract, independent of geometry storage.
 * Caller must serialize access and establish scope/provenance independently.
 * TRACKED means observed writers participated, not complete native coverage.
 * This type does not authorize publication or clear any native journal. */
namespace blender::bke::multires_journal {

enum class Coverage : uint8_t { Empty, Tracked, Unknown, Invalid };
enum class Writer : uint8_t { Tracked, Untracked, DerivedOnly, Unclassified };
enum class Boundary : uint8_t {
  FullPositionPublication,
  IndependentlyVerifiedCleanBinding,
  PartialOrFailed,
  AttributeOnly,
};

struct Scope {
  uint64_t owner = 0;
  uint64_t view = 0;
  uint64_t publication = 0;
  int level = 0;
  int grids = 0;
  int area = 0;

  bool valid() const
  {
    return owner != 0 && view != 0 && publication != 0 &&
           level > 0 && grids > 0 && area > 0;
  }
  bool operator==(const Scope &other) const
  {
    return owner == other.owner && view == other.view &&
           publication == other.publication && level == other.level &&
           grids == other.grids && area == other.area;
  }
  bool same_layout(const Scope &other) const
  {
    return owner == other.owner && view == other.view &&
           level == other.level && grids == other.grids && area == other.area;
  }
};

class Observation {
  Scope scope_{};
  Coverage coverage_ = Coverage::Invalid;

 public:
  const Scope &scope() const { return scope_; }
  Coverage coverage() const { return coverage_; }

  /* Attaching to an existing live view does not prove it is clean. */
  void attach_unknown(const Scope &scope)
  {
    if (!scope.valid() || scope_.valid()) {
      coverage_ = Coverage::Invalid;
      return;
    }
    scope_ = scope;
    coverage_ = Coverage::Unknown;
  }

  void observe(const Scope &scope, const Writer writer)
  {
    if (!scope.valid() || !(scope == scope_)) {
      coverage_ = Coverage::Invalid;
      return;
    }
    if (coverage_ == Coverage::Invalid) {
      return;
    }
    switch (writer) {
      case Writer::Tracked:
        if (coverage_ == Coverage::Empty) {
          coverage_ = Coverage::Tracked;
        }
        break;
      case Writer::DerivedOnly:
        /* Caller has independent evidence of no persistent edit AND no
         * change in coordinate indexing/frame. Otherwise use Unclassified. */
        break;
      case Writer::Untracked:
      case Writer::Unclassified:
      default:
        coverage_ = Coverage::Unknown;
        break;
    }
  }

  void invalidate() { coverage_ = Coverage::Invalid; }

  /* Caller supplies observed boundary evidence, not merely cleared flags.
   * For same-view full publication require the next epoch and identical
   * scope/layout. A verified clean binding can establish a new scope even
   * after invalidation, provided publication identity advances within the
   * same owner/view. Never silently wrap the epoch. */
  bool boundary(const Scope &next, const Boundary evidence)
  {
    if (evidence == Boundary::PartialOrFailed || evidence == Boundary::AttributeOnly) {
      if (!(next == scope_)) {
        invalidate();
      }
      return false;
    }
    if (!next.valid()) {
      invalidate();
      return false;
    }
    if (evidence == Boundary::FullPositionPublication) {
      if (!scope_.valid() || !scope_.same_layout(next) ||
          scope_.publication == std::numeric_limits<uint64_t>::max() ||
          next.publication != scope_.publication + 1)
      {
        invalidate();
        return false;
      }
    }
    else if (evidence == Boundary::IndependentlyVerifiedCleanBinding) {
      if (scope_.valid() && scope_.owner == next.owner && scope_.view == next.view &&
          next.publication <= scope_.publication)
      {
        invalidate();
        return false;
      }
    }
    else {
      invalidate();
      return false;
    }
    scope_ = next;
    coverage_ = Coverage::Empty;
    return true;
  }
};

/* Initial runtime adapter: attach unknown, never infer a verified clean
 * binding from a flag or writer notification. Counts are lifetime counts
 * for the containing CCG, including observations before first binding.
 * All access is under the existing CCG journal mutex. */
inline bool runtime_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_SHARED_AUDIT");
  return value && value[0] == '1' && value[1] == '\0';
}

struct RuntimeObservation {
  Observation observation;
  uint64_t tracked = 0;
  uint64_t untracked = 0;
  uint64_t invalidations = 0;
  bool exhausted = false;

  void increment(uint64_t &counter)
  {
    if (counter == std::numeric_limits<uint64_t>::max()) {
      exhausted = true;
      observation.invalidate();
    }
    else {
      ++counter;
    }
  }

  void bind_unknown(const Scope &scope)
  {
    if (exhausted || !scope.valid()) {
      observation.invalidate();
      return;
    }
    if (!observation.scope().valid()) {
      observation.attach_unknown(scope);
      if (invalidations != 0) {
        observation.invalidate();
      }
    }
    else if (!(observation.scope() == scope)) {
      invalidate();
    }
  }

  void record(Writer writer)
  {
    if (writer == Writer::Tracked) {
      increment(tracked);
    }
    else if (writer != Writer::DerivedOnly) {
      increment(untracked);
    }
    if (!exhausted && observation.scope().valid()) {
      observation.observe(observation.scope(), writer);
    }
  }

  void invalidate()
  {
    increment(invalidations);
    observation.invalidate();
  }
};

}  // namespace blender::bke::multires_journal
