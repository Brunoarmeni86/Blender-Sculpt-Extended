/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <vector>
#include "smooth_csr.hh"
#include "historical/d13_smooth_recovery.hh"
namespace stable01_smooth {
struct Point { float x, y, z; };
struct Workset {
  std::vector<Point> positions, normals;
  std::vector<int> offsets, neighbors, active;
  std::vector<float> weights;
  float reference_edge = 0.0f;
  double radius = 0.0;
  bool force_full_positions = false; // reference path for qualification
};
/* Read-only input, compact absolute coordinates on success. No CPU fallback. */
bool solve_cuda(const Workset &work,
                sculpt_physics::smooth_recovery_d13::Policy policy,
                std::vector<Point> &output);
bool solve_cuda(const Workset &work,
                sculpt_physics::smooth_recovery_d13::Policy policy,
                std::vector<Point> &output,
                const std::vector<int> &csr_offsets,
                const std::vector<int> &csr_neighbors);
}
