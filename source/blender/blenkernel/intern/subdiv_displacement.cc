/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "BKE_subdiv.hh"

#include "MEM_guardedalloc.h"

namespace blender::bke::subdiv {

void displacement_detach(Subdiv *subdiv)
{
  Displacement *detached = nullptr;
  {
    const auto reader_binding_lock = displacement_lock_multires_fixture_read();
    /* Withdraw the published binding before destroying its user data.
     * Registered diagnostic observers use the same boundary. This does
     * not make detach legal while a numeric evaluation is using Subdiv:
     * the caller must still quiesce those jobs and own Subdiv lifetime. */
    detached = subdiv->displacement_evaluator;
    subdiv->displacement_evaluator = nullptr;
    /* Correction indexes borrow the old binding's directories. Never
     * retain them when a cached descriptor is rebound. */
    subdiv->rc2_bound_residuals = {};
    subdiv->rc2_bound_residual_ranges = {};
    subdiv->rc2_bound_residual_area = 0;
    subdiv->rc2_force_scalar = false;
    subdiv->rc2_tangent_low_shadow = {};
    subdiv->rc2_tangent_low_directory = nullptr;
    subdiv->rc2_tangent_low_area = 0;
    subdiv->rc2_raw_position_shadow = {};
  }
  if (!detached) {
    return;
  }
  /* The Multires callback retains its census registration through cleanup.
   * No additional lock is held here across the callback or destructor. */
  if (detached->free != nullptr) {
    detached->free(detached);
  }
  MEM_delete(detached);
}

}  // namespace blender::bke::subdiv
