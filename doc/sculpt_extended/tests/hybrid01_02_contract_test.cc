/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_separate_low_response.hh"
#include "BKE_multires_seam_solver_stable01.hh"
#include "BKE_multires_hybrid_response.hh"
#include "BKE_multires_hybrid_subdivide.hh"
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
  namespace hybrid = blender::bke::multires_corrections::hybrid;
  int mapped=-1;
  for (int sample=0; sample<9; ++sample) {
    assert(hybrid::coincident_subdivide_sample(2,3,sample,mapped));
    assert(mapped==(sample/3)*10+(sample%3)*2);
  }
  const int previous=mapped;
  assert(!hybrid::coincident_subdivide_sample(2,3,9,mapped));
  assert(mapped==previous);
  assert(!hybrid::coincident_subdivide_sample(3,2,0,mapped));
  /* Same physical corner identities, different PTEX lattice stride.
   * Reordered reader enumeration is allowed, but duplicate/foreign or
   * noncoincident target slots may never pass. */
  const std::array<uint64_t, 4> old_reads{{25 + 6, 2 * 25 + 5, 0, 0}};
  const std::array<uint64_t, 4> new_reads{{2 * 81 + 18, 81 + 20, 0, 0}};
  assert(hybrid::coincident_reader_slots_match(3,4,32,old_reads,2,new_reads,2));
  auto bad_reads = new_reads;
  ++bad_reads[0];
  assert(!hybrid::coincident_reader_slots_match(3,4,32,old_reads,2,bad_reads,2));
  bad_reads = {new_reads[0], new_reads[0], 0, 0};
  assert(!hybrid::coincident_reader_slots_match(3,4,32,old_reads,2,bad_reads,2));
  assert(!hybrid::coincident_reader_slots_match(3,4,2,old_reads,2,new_reads,2));
  assert(!hybrid::coincident_reader_slots_match(3,4,32,old_reads,2,new_reads,1));
  assert(!hybrid::coincident_reader_slots_match(3,4,32,old_reads,-1,new_reads,-1));
  assert(hybrid::coincident_reader_slots_match(3,4,32,old_reads,0,new_reads,0));
  std::vector<float> coefficients{99};
  const std::vector<std::vector<double>> local{{1,0,0},{0,1,0},{0,0,1}};
  assert(hybrid::propose(local,{1,-2,3},coefficients));
  assert((coefficients==std::vector<float>{1,-2,3}));
  const auto saved_coefficients=coefficients;
  assert(!hybrid::propose(local,{1,2},coefficients));
  assert(coefficients==saved_coefficients);
  const std::vector<std::vector<double>> coupled{
    {1,0,0,1,0,0},{0,1,0,0,1,0},{0,0,1,0,0,1}};
  assert(hybrid::propose(coupled,{2,4,6},coefficients));
  assert(coefficients.size()==6);
  for(int a=0;a<3;++a) assert(coefficients[a]+coefficients[a+3]==2*(a+1));
  /* Small coupled responses need further projection passes even when
   * a different reader has an order-one response. */
  const double tiny = std::ldexp(1.0, -70);
  const std::vector<std::vector<double>> disparate{
    {1,0,0,0,0,0}, {0,1,0,0,0,0}, {0,0,1,0,0,0},
    {0,0,0,1,1,0}, {0,0,0,0,1,0}, {0,0,0,0,0,1}};
  assert(hybrid::propose(disparate, {1,2,3,tiny,2*tiny,-tiny}, coefficients));
  assert(coefficients.size() == 6);
  assert(double(coefficients[3]) == -tiny && double(coefficients[4]) == 2*tiny &&
         double(coefficients[5]) == -tiny);
  /* The 3x3 analytic pivot guard can route a small-scale response to the
   * iterative fallback; both paths must honor the same stopping policy. */
  const float weak = std::ldexp(1.0f, -45);
  const std::array<sym::F3,3> weak_columns{{{1,0,0},{0,weak,0},{0,weak,weak}}};
  assert(!low::propose_local_analytic({1,tiny,2*tiny}, weak_columns, out));
  assert(low::propose_low({1,tiny,2*tiny}, weak_columns, out));
  assert(double(out[1]) * double(weak) == -tiny);
  assert(double(out[2]) * double(weak) == 2*tiny);
  const auto saved_disparate = coefficients;
  auto inconsistent = disparate;
  inconsistent.push_back(disparate[3]);
  inconsistent.push_back(disparate[4]);
  inconsistent.push_back(disparate[5]);
  assert(!hybrid::propose(inconsistent, {1,2,3,tiny,2*tiny,-tiny,0,2*tiny,-tiny},
                          coefficients));
  assert(coefficients == saved_disparate);

}
