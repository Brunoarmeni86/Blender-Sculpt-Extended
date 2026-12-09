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
  /* Correction indexes borrow the old displacement binding's directories.
   * Never retain them when a cached descriptor is rebound. */
  subdiv->rc2_bound_residuals = {};
  subdiv->rc2_bound_residual_ranges = {};
  subdiv->rc2_bound_residual_area = 0;
  subdiv->rc2_force_scalar = false;
  subdiv->rc2_tangent_low_shadow = {};
  subdiv->rc2_tangent_low_directory = nullptr;
  subdiv->rc2_tangent_low_area = 0;
  subdiv->rc2_raw_position_shadow = {};
  if (subdiv->displacement_evaluator == nullptr) {
    return;
  }
  if (subdiv->displacement_evaluator->free != nullptr) {
    subdiv->displacement_evaluator->free(subdiv->displacement_evaluator);
  }
  MEM_delete(subdiv->displacement_evaluator);
  subdiv->displacement_evaluator = nullptr;
}

}  // namespace blender::bke::subdiv
