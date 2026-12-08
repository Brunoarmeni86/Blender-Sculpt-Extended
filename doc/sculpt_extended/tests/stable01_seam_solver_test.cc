/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_seam_solver_stable01.hh"
#include "BKE_multires_reconstruction_audit.hh"
#include <cassert>
#include <limits>
#include <cstdio>

int main()
{
  using namespace blender::bke::multires_seam_solver;
  using namespace blender::bke::multires_reconstruction_audit;
  assert(writable(true,true,false,0.5f));
  assert(!writable(false,true,false,0.0f));
  assert(!writable(true,false,false,0.0f));
  assert(!writable(true,true,true,0.0f));
  assert(!writable(true,true,false,1.0f));
  assert(!writable(true,true,false,-0.1f));
  assert(!writable(true,true,false,std::numeric_limits<float>::quiet_NaN()));
  System s;
  s.rows=2; s.columns=2;
  s.jacobian[0][0]=0.5; s.jacobian[0][1]=0.5;
  s.jacobian[1][0]=0.5; s.jacobian[1][1]=0.5;
  s.residual[0]=1.0; s.residual[1]=1.0;
  s.limits[0]=2.0; s.limits[1]=2.0;
  Step x{};
  assert(solve(s,x));
  assert(std::abs(x[0]-1.0)<1e-6 && std::abs(x[1]-1.0)<1e-6);
  s.limits[0]=0.25;
  assert(solve(s,x));
  assert(std::abs(x[0]-0.25)<1e-9 && std::abs(x[1]-0.25)<1e-6);
  const Step previous=x;
  s.jacobian={};
  assert(!solve(s,x) && x==previous);
  s.jacobian[0][0]=std::numeric_limits<double>::infinity();
  assert(!solve(s,x) && x==previous);
  s.jacobian[0][0]=1.0; s.rows=max_rows+1;
  assert(!solve(s,x) && x==previous);
  s.rows=1; s.residual[0]=0.0;
  assert(!solve(s,x) && x==previous);
  s.residual[0]=1.0; s.limits[0]=0.0;
  assert(!solve(s,x) && x==previous);
  using P=std::array<float,3>;
  const P target{1,0,0}, before{0,0,0}, after{0.5f,0,0};
  assert(residual_progress(target,before,after,true)==ResidualProgress::Improved);
  assert(residual_progress(target,before,after,false)==ResidualProgress::Rejected);
  assert(residual_progress(target,target,after,true)==ResidualProgress::Rejected);
  System constrained;
  constrained.rows=1; constrained.columns=2;
  constrained.jacobian[0][0]=1.0;
  constrained.residual[0]=1.0;
  constrained.limits[0]=2.0; constrained.limits[1]=2.0;
  Constraints c; c.columns=2;
  Step equal{}; equal[0]=1.0; equal[1]=-1.0;
  assert(c.add(equal) && c.rank==1);
  assert(c.add(equal) && c.rank==1);
  assert(solve_constrained(constrained,c,x));
  assert(std::abs(x[0]-1.0)<1e-6 && std::abs(x[0]-x[1])<1e-12);
  Step freeze{}; freeze[0]=1.0;
  assert(c.add(freeze) && c.rank==2);
  assert(!solve_constrained(constrained,c,x));
  freeze[0]=std::numeric_limits<double>::quiet_NaN();
  assert(!c.add(freeze));
  System prediction;
  prediction.rows=1; prediction.columns=1;
  prediction.jacobian[0][0]=2; prediction.residual[0]=4;
  Step best{},worse{}; best[0]=2; worse[0]=1;
  assert(predicted_error_squared(prediction,best)==0);
  assert(predicted_error_squared(prediction,worse)==4);
  prediction.rows=0;
  assert(std::isinf(predicted_error_squared(prediction,best)));
  ResponseError error;
  assert(error.add(0.5,0.25));
  assert(error.add(-0.5,-0.5));
  assert(error.samples==2 && error.max_abs==0.25 && error.sum_squared==0.0625 &&
         error.numeric_squared==0.3125);
  assert(!error.add(std::numeric_limits<double>::infinity(),0.0) && !error.valid);
  assert(!error.add(0.0,0.0) && error.samples==2);
  const auto footprint=[](std::size_t i,std::vector<uint64_t> &slots) {
    const std::array<std::vector<uint64_t>,4> cases{{{1,2},{2,3},{3,4},{9}}};
    slots=cases[i];
    return true;
  };
  auto components=overlap_components(4,5,7,footprint);
  assert(components.complete && components.components==2 && components.largest==3 &&
         components.unique_slots==5 && components.visits==7);
  assert(!overlap_components(4,4,7,footprint).complete);
  assert(!overlap_components(4,5,6,footprint).complete);
  assert(!overlap_components(129,100,100,footprint).complete);
  assert(!overlap_components(1,5,5,[](std::size_t,std::vector<uint64_t>&){return false;}).complete);
  assert(!overlap_components(1,5,5,[](std::size_t,std::vector<uint64_t>&){return true;}).complete);
  std::vector<uint64_t> writers{2,8};
  assert(!append_connected_writers(writers,{1,3},false,4));
  assert((writers==std::vector<uint64_t>{2,8}));
  assert(!append_connected_writers(writers,{5,3},true,4));
  assert(append_connected_writers(writers,{2,3,7,9},true,4));
  assert((writers==std::vector<uint64_t>{2,3,7,8}));
  assert(!append_connected_writers(writers,{10},true,4));
  System wide;
  wide.columns=max_columns;
  wide.rows=max_columns;
  Constraints wide_constraints;
  wide_constraints.columns=wide.columns;
  for (std::size_t j=0;j<wide.columns;++j) {
    wide.jacobian[j][j]=1.0;
    wide.residual[j]=1.0;
    wide.limits[j]=2.0;
  }
  /* The first and fourth writer share a fixed output. */
  Step cross{};
  cross[0]=1.0; cross[9]=-1.0;
  assert(wide_constraints.add(cross));
  assert(solve_constrained(wide,wide_constraints,x));
  assert(std::abs(x[0]-x[9])<1e-12);
  for (std::size_t j=0;j<wide.columns;++j)
    assert(std::abs(x[j]-1.0)<1e-6);
  assert(predicted_error_squared(wide,x)<1e-12);
  SparseFactor sparse;
  bool reused=false;
  Step dense=x,sparse_step{};
  assert(sparse.solve_proposal(wide,wide_constraints,sparse_step,reused) && !reused);
  assert(sparse.nonzeros()>0 && sparse.nonzeros()<wide.rows*wide.columns);
  for (std::size_t j=0;j<wide.columns;++j)
    assert(std::abs(sparse_step[j]-dense[j])<1e-10);
  wide.residual[1]=0.5;
  assert(sparse.solve_proposal(wide,wide_constraints,sparse_step,reused) && reused);
  assert(solve_constrained(wide,wide_constraints,dense));
  for (std::size_t j=0;j<wide.columns;++j)
    assert(std::abs(sparse_step[j]-dense[j])<1e-10);
  wide.jacobian[1][1]=2.0;
  assert(sparse.solve_proposal(wide,wide_constraints,sparse_step,reused) && !reused);
  assert(solve_constrained(wide,wide_constraints,dense));
  for (std::size_t j=0;j<wide.columns;++j)
    assert(std::abs(sparse_step[j]-dense[j])<1e-10);
  const Step saved_step=sparse_step;
  wide.residual[2]=std::numeric_limits<double>::quiet_NaN();
  assert(!sparse.solve_proposal(wide,wide_constraints,sparse_step,reused));
  assert(sparse_step==saved_step);
  wide.residual[2]=1.0;
  wide.jacobian[2][2]=std::numeric_limits<double>::infinity();
  assert(!sparse.solve_proposal(wide,wide_constraints,sparse_step,reused));
  assert(sparse_step==saved_step);
  std::puts("STABLE01_SEAM_SOLVER_PASS");
}
