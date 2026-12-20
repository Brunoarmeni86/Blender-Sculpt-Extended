/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "brush_solver_backend.hh"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>

namespace sculpt_physics {
namespace {

class CpuBrushSolverBackend final : public BrushSolverBackend {
 public:
  BackendKind kind() const override
  {
    return BackendKind::Cpu;
  }

  std::size_t add_particle(const Vec3 position, const double inverse_mass) override
  {
    return world_.add_particle(position, inverse_mass);
  }

  void add_bond(const std::size_t a,
                const std::size_t b,
                const double compliance) override
  {
    world_.add_bond(a, b, compliance);
  }

  void begin_stroke() override
  {
    world_.begin_stroke();
  }

  bool set_targets(const std::vector<World::BrushTargetInput> &targets) override
  {
    return world_.set_brush_targets(targets);
  }

  void step_local(const double dt,
                  const int substeps,
                  const int iterations,
                  const int bond_hops) override
  {
    world_.step_local(dt, substeps, iterations, bond_hops);
  }

  const std::vector<Particle> &particles() const override
  {
    return world_.particles();
  }

 private:
  World world_;
};

}  // namespace

BackendKind backend_kind_from_name(const std::string_view name)
{
  std::string normalized(name);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) {
    return char(std::tolower(c));
  });
  if (normalized.empty() || normalized == "auto") {
    return BackendKind::Auto;
  }
  if (normalized == "cpu") {
    return BackendKind::Cpu;
  }
  if (normalized == "warp" || normalized == "warp-cuda" || normalized == "cuda") {
    return BackendKind::WarpCuda;
  }
  throw std::invalid_argument("unknown sculpt physics backend");
}

std::unique_ptr<BrushSolverBackend> create_brush_solver_backend(const BackendKind requested,
                                                                 BackendKind *selected)
{
  /* Auto selects CPU until the pinned Warp AOT module has passed parity and
   * failure-atomicity tests. An explicit Warp request currently takes the same
   * safe fallback rather than returning a partially initialized backend. */
  (void)requested;
  if (selected != nullptr) {
    *selected = BackendKind::Cpu;
  }
  return std::make_unique<CpuBrushSolverBackend>();
}

}  // namespace sculpt_physics
