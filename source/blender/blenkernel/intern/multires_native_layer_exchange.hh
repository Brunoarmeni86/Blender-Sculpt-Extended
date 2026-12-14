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

  bool reserve(const std::size_t page_count, const bool has_axis, const bool has_low)
  {
    return pages.reserve(page_count) && axis.reserve(has_axis ? 1 : 0) &&
           low.reserve(has_low ? 1 : 0);
  }
};

}  // namespace blender::bke::multires_transaction
