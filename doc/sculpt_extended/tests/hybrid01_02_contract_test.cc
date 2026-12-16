/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_separate_low_response.hh"
#include "BKE_multires_seam_solver_stable01.hh"
#include <cassert>
#include <limits>
int main()
{
  namespace low = blender::bke::multires_corrections::separate;
  namespace sym = blender::bke::multires_corrections::symmetry;
  namespace seam = blender::bke::multires_seam_solver;
  const std::array<sym::F3,3> identity{{{1,0,0},{0,1,0},{0,0,1}}};
  sym::F3 out{9,9,9};
  assert(low::propose_local_analytic({1,-2,1e-20},identity,out));
  assert(out[0]==1 && out[1]==-2 && out[2]!=0);
  const auto saved=out;
  const std::array<sym::F3,3> singular{{{1,0,0},{1,0,0},{0,0,0}}};
  assert(!low::propose_local_analytic({0,1,0},singular,out));
  assert(out==saved);
  assert(!low::propose_local_analytic({std::numeric_limits<double>::infinity(),0,0},identity,out));
  assert(out==saved);
  assert(low::propose_low({0,0,0},singular,out));
  assert((out==sym::F3{}));
  assert(low::propose_low({1,0,0},singular,out));
  assert(out[0]+out[1]==1);
  const std::vector<std::vector<uint64_t>> footprints{{10},{20},{10,20},{30},{30}};
  std::vector<std::size_t> labels{99};
  auto footprint=[&](std::size_t i,std::vector<uint64_t>& slots) {
    slots=footprints[i]; return true;
  };
  auto result=seam::overlap_components(5,3,6,footprint,&labels);
  assert(result.complete && result.components==2 && result.largest==3);
  assert((labels==std::vector<std::size_t>{0,0,0,3,3}));
  const auto prior=labels;
  assert(!seam::overlap_components(5,2,6,footprint,&labels).complete);
  assert(labels==prior);
  assert(!seam::overlap_components(5,3,5,footprint,&labels).complete);
  assert(labels==prior);
}
