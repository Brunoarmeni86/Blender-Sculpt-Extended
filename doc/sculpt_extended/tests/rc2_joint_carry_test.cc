/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_tangent_low_stable01.hh"
#include <cstdlib>
#include <iostream>
using namespace blender::bke::multires_layer_residual;
static void check(bool ok, const char *label)
{
  if (!ok) { std::cerr << "FAIL " << label << '\n'; std::exit(1); }
  std::cout << "PASS " << label << '\n';
}
int main()
{
  /* Two reader equations share one writer. The exact solution must also
   * preserve the zero-response constraint on the second reader. */
  std::vector<float> coupled;
  const std::vector<std::vector<double>> matrix{{0.5,0.5},{0.5,-0.5}};
  check(blender::bke::multires_corrections::solve_tangent_low(
        matrix,{0x1p-24,0.0},coupled) && coupled.size()==2 &&
        coupled[0]==0x1p-24f && coupled[1]==0x1p-24f,
        "D3d coupled shared writer and exact zero constraint");
  constexpr int uid=7, level=4;
  constexpr uint32_t area=81;
  const AxisRecord a{uid,11,level,10,{1,2,3},0x33800000};
  const Record b{uid,22,level,11,{4,5,6},{0,0x33800000,0}};
  const AxisRecord c{uid,33,level,12,{7,8,9},0xb3800000};
  auto changed=a; changed.expected_high[0]=10; changed.tangent_z=0x34000000;
  const auto before=[&](const auto &r) {
    return r.corner_id==11 ? r.expected_high==a.expected_high :
           r.corner_id==22 ? r.expected_high==b.expected_high : r.expected_high==c.expected_high;
  };
  const auto after=[&](const auto &r) {
    return r.corner_id==11 ? r.expected_high==changed.expected_high : before(r);
  };
  const CorrectionState prior{{a},{b}};
  CorrectionState out;
  check(reconcile_corrections(prior, {}, {}, {}, uid, level, area, before, before, out) &&
        out.axis.size()==1 && out.low.size()==1 && same_axis_record(out.axis[0],a) &&
        same_record(out.low[0],b), "D3 prior baseline exact no-edit");
  check(!reconcile_corrections(prior, {}, {}, {}, uid, level, area, after, after, out) &&
        out.axis.size()==1 && out.low.size()==1 && same_axis_record(out.axis[0],a) &&
        same_record(out.low[0],b), "D3 stale prior refuses without changing output");
  const Record shared{uid,11,level,10,a.expected_high,{0x33800000,0,0}};
  const CorrectionState both{{a},{shared}};
  CorrectionState both_out;
  check(!reconcile_corrections(both, {{11,10}}, {{a,changed}}, {},
        uid,level,area,before,after,both_out) &&
        both_out.axis.empty() && both_out.low.empty(), "D3 shared key requires both edits");
  check(reconcile_corrections(both, {{11,10}}, {{a,std::nullopt}}, {{shared,std::nullopt}},
        uid,level,area,before,after,both_out) && both_out.axis.empty() && both_out.low.empty(),
        "D3b trial explicitly revokes both stale terms");
  auto next_shared=shared; next_shared.expected_high=changed.expected_high;
  next_shared.low[0]=0x33000000;
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.low.size()==1 &&
        same_record(both_out.low[0],next_shared), "D3c replace stale Low with solved term");
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.axis.size()==1 &&
        same_axis_record(both_out.axis[0],changed) && same_record(both_out.low[0],next_shared),
        "D3d2 regenerated Axis and Low share final High");
  auto stale_solution=next_shared; stale_solution.expected_high=shared.expected_high;
  check(!reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,stale_solution}},
        uid,level,area,before,after,both_out) && both_out.low.size()==1 &&
        same_record(both_out.low[0],next_shared), "D3c stale solved High preserves prior output");
  check(reconcile_corrections(both, {{11,10}}, {{a,changed}}, {{shared,next_shared}},
        uid,level,area,before,after,both_out) && both_out.axis.size()==1 &&
        both_out.low.size()==1 && same_axis_record(both_out.axis[0],changed) &&
        same_record(both_out.low[0],next_shared), "D3 explicit paired edit at shared key");
  check(reconcile_corrections(prior,{{11,10},{33,12}},{{a,changed},{std::nullopt,c}},{},
          uid,level,area,before,after,out) &&
          out.axis.size()==2 && same_axis_record(out.axis[0],changed) &&
          same_axis_record(out.axis[1],c) && out.low.size()==1 && same_record(out.low[0],b),
          "paired update and untouched Low");
  const auto intact=[&](){return out.axis.size()==2 && same_axis_record(out.axis[0],changed) &&
     same_axis_record(out.axis[1],c) && out.low.size()==1 && same_record(out.low[0],b);};
  check(!reconcile_corrections(prior,{{11,10},{22,11}},{{a,changed}},{},
        uid,level,area,before,after,out) && intact(), "Low refusal leaves Axis output untouched");
  auto stale=a; stale.tangent_z=0x34000000;
  check(!reconcile_corrections(prior,{{11,10}},{{stale,changed}},{},
        uid,level,area,before,after,out) && intact(), "stale Axis expected bits");
  check(!reconcile_corrections(prior,{{33,12}},{{std::nullopt,c}},{},
        uid,level,area,before,after,out) && intact(), "retained Axis High changed");
  auto edge=c; edge.sample=0;
  check(!reconcile_corrections(prior,{{11,10},{33,0}},{{a,changed},{std::nullopt,edge}},{},
        uid,level,area,before,after,out) && intact(), "edge Axis refused");
  auto invalid=changed; invalid.tangent_z=0x7f800000;
  check(!reconcile_corrections(prior,{{11,10}},{{a,invalid}},{},
        uid,level,area,before,after,out) && intact(), "nonfinite Axis refused");
  const CorrectionState committed=out;
  check(reconcile_corrections(committed,{{11,10},{22,11}},{{changed,std::nullopt}},{{b,std::nullopt}},
        uid,level,area,after,after,out) && out.axis.size()==1 &&
        same_axis_record(out.axis[0],c) && out.low.empty(), "second commit explicit revoke");
  check(reconcile_corrections(out,{{33,12}},{{c,std::nullopt}},{},
        uid,level,area,after,after,out) && out.axis.empty() && out.low.empty(),
        "aliased input/output safe exact empty");
}
