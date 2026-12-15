/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_sparse_owned_exchange.hh"

#include "DNA_modifier_types.h"
#include "MEM_guardedalloc.h"

namespace blender::bke::multires_transaction {

/* Retains the alternate original or proposed payload without pinning a
 * descriptor directory, evaluator or view. The caller must enforce the
 * native exclusion boundary and release slot bindings before retirement. */
struct NativeLayerExchange {
  using Grid = float[3];
  struct PageRelease {
    void operator()(Grid *p) const noexcept { MEM_delete(p); }
  };
  struct AxisRelease {
    void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); }
  };
  struct LowRelease {
    void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); }
  };
  using PageSwap = SparseOwnedExchange<Grid, PageRelease>;
  using AxisSwap = SparseOwnedExchange<MultiresLayerAxisStage, AxisRelease>;
  using LowSwap = SparseOwnedExchange<MultiresLayerResidualStage, LowRelease>;

  PageSwap pages;
  AxisSwap axis;
  LowSwap low;
  int next_axis_count = 0, next_low_count = 0;
  int old_axis_count = 0, old_low_count = 0;

  void release_binding() noexcept
  {
    pages.release_binding();
    axis.release_binding();
    low.release_binding();
  }

  /* Transfer all three groups as one externally serialized ownership
   * operation. Check every group before the first nonallocating move.
   * The destination must be a new escrow, not an installed layer.
   * No live slot or evaluator is touched, and a transfer is not proof
   * that unknown aliases can safely be destroyed. */
  bool transfer_unbound_to(NativeLayerExchange &destination) noexcept
  {
    if (this == &destination || destination.next_axis_count || destination.next_low_count ||
        destination.old_axis_count || destination.old_low_count ||
        !pages.can_transfer_unbound_to(destination.pages) ||
        !axis.can_transfer_unbound_to(destination.axis) ||
        !low.can_transfer_unbound_to(destination.low)) return false;
    /* With caller exclusion all preconditions remain true: disjoint
     * member objects, no callbacks and no allocations between groups. */
    pages.transfer_unbound_to(destination.pages);
    axis.transfer_unbound_to(destination.axis);
    low.transfer_unbound_to(destination.low);
    std::swap(next_axis_count,destination.next_axis_count);
    std::swap(next_low_count,destination.next_low_count);
    std::swap(old_axis_count,destination.old_axis_count);
    std::swap(old_low_count,destination.old_low_count);
    return true;
  }

  bool reserve(const std::size_t page_count, const bool has_axis, const bool has_low)
  {
    return pages.reserve(page_count) && axis.reserve(has_axis ? 1 : 0) &&
           low.reserve(has_low ? 1 : 0);
  }

  bool ready_for(const MultiresSculptLayer &layer,
                 const int installed_axis,
                 const int installed_low) const noexcept
  {
    return (!pages.size() || pages.ready()) && (!axis.size() || axis.ready()) &&
           (!low.size() || low.ready()) && layer.axis_stage_num == installed_axis &&
           layer.residual_stage_num == installed_low &&
           bool(layer.axis_stage) == bool(installed_axis) &&
           bool(layer.residual_stage) == bool(installed_low);
  }

  /* The caller holds exclusion and has just checked the bound slots and
   * counts. The same operation restores the previous owned payload. */
  void exchange_group_unchecked(const int group,
                               MultiresSculptLayer &layer,
                               int &alternate_axis,
                               int &alternate_low) noexcept
  {
    if (group == 1) {
      if (pages.size()) pages.exchange_unchecked();
    }
    if (group == 2) {
      if (axis.size()) axis.exchange_unchecked();
      std::swap(layer.axis_stage_num, alternate_axis);
    }
    if (group == 3) {
      if (low.size()) low.exchange_unchecked();
      std::swap(layer.residual_stage_num, alternate_low);
    }
  }

  void exchange_unchecked(MultiresSculptLayer &layer,
                          int &alternate_axis,
                          int &alternate_low) noexcept
  {
    for (int group = 1; group <= 3; ++group) {
      exchange_group_unchecked(group, layer, alternate_axis, alternate_low);
    }
  }
};

}  // namespace blender::bke::multires_transaction
