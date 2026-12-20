/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "physics_core.hh"

#include <memory>
#include <string_view>

namespace sculpt_physics {

enum class BackendKind {
  Auto,
  Cpu,
  WarpCuda,
};

BackendKind backend_kind_from_name(std::string_view name);

/* Brush-facing solver contract. Blender remains responsible for selection,
 * symmetry, masks, automasking and Undo. Backends receive only exact particle
 * targets and return positions; this keeps CPU and GPU paths behaviorally
 * comparable and prevents backend code from reaching editor state. */
class BrushSolverBackend {
 public:
  virtual ~BrushSolverBackend() = default;

  virtual BackendKind kind() const = 0;
  virtual std::size_t add_particle(Vec3 position, double inverse_mass) = 0;
  virtual void add_bond(std::size_t a, std::size_t b, double compliance) = 0;
  virtual void begin_stroke() = 0;
  virtual bool set_targets(const std::vector<World::BrushTargetInput> &targets) = 0;
  virtual void step_local(double dt, int substeps, int iterations, int bond_hops) = 0;
  virtual const std::vector<Particle> &particles() const = 0;
};

/* WarpCUDA is intentionally unavailable until its pinned AOT/APIC artifact is
 * present. Auto and an unavailable explicit GPU request fall back to the CPU
 * reference so enabling an experimental backend never disables a brush. */
std::unique_ptr<BrushSolverBackend> create_brush_solver_backend(
    BackendKind requested, BackendKind *selected = nullptr);

}  // namespace sculpt_physics
