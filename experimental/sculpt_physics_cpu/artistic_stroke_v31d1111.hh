#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <cstddef>
#include "artistic_material_v31d1110.hh"
namespace sculpt_physics::artistic_v31d1110 {
struct StrokeSegment {
 double distance, seconds, pressure_start, pressure_end, radius;
};
struct StrokeDose { double moving, stationary; std::size_t subdivisions; };
// Integrated linear pressure; additive for subdivisions of the same segment.
// Distance and stationary exposure are separate channels. Caller chooses
// action-specific time accumulation; no automatic double application.
inline StrokeDose integrate(StrokeSegment s) {
 if(!std::isfinite(s.distance)||!std::isfinite(s.seconds)||
    !std::isfinite(s.pressure_start)||!std::isfinite(s.pressure_end)||
    !std::isfinite(s.radius)||s.distance<0||s.seconds<0||s.radius<=0)
  throw std::invalid_argument("invalid stroke segment");
 double p=.5*(std::clamp(s.pressure_start,0.,1.)+std::clamp(s.pressure_end,0.,1.));
 double steps=std::ceil(s.distance/s.radius*8.);
 if(!std::isfinite(steps)||steps>4096)throw std::invalid_argument("stroke work budget");
 return {s.distance*p,s.seconds*p,static_cast<std::size_t>(std::max(1.,steps))};
}

// Exact mean of the piecewise-linear material law for a linear ramp
// between clamped endpoint pressures, with frozen compaction and grain.
// Geometry/contact weights are not integrated here.
inline Response mean_material_response(const Profile& p,double p0,double p1,
                                       double compaction,double grain) {
 if(!std::isfinite(p0)||!std::isfinite(p1))
  throw std::invalid_argument("nonfinite pressure ramp");
 const double a=std::clamp(std::min(p0,p1),0.,1.);
 const double b=std::clamp(std::max(p0,p1),0.,1.);
 validate_profile(p);
 if(a==b)return evaluate(p,a,compaction,grain);
 auto average=[](Response x,Response y,double w){
  return Response{x.deposit*(1-w)+y.deposit*w,x.transport*(1-w)+y.transport*w,
   x.drag*(1-w)+y.drag*w,x.sink*(1-w)+y.sink*w,
   x.elastic_sink*(1-w)+y.elastic_sink*w,x.plastic_sink*(1-w)+y.plastic_sink*w};
 };
 if(a<p.yield&&p.yield<b){
  const auto left=evaluate(p,a+(p.yield-a)*.5,compaction,grain);
  const auto right=evaluate(p,p.yield+(b-p.yield)*.5,compaction,grain);
  return average(left,right,(b-p.yield)/(b-a));
 }
 return evaluate(p,a+(b-a)*.5,compaction,grain);
}
}
