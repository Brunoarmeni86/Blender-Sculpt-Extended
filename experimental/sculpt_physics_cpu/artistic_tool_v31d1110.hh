#pragma once
#include "artistic_material_v31d1110.hh"
namespace sculpt_physics::artistic_v31d1110 {
enum class Action { Build, Push, Smear, Gather, Press, Compress, Compact, Melt };
struct Intent {
 double native_deposit; // native Clay Strips target, in object length units
 double dose_length; // integrated stroke dose in object length units
 double pressure, compaction, grain_alignment;
};
struct Target {
 double normal_deposit, axial_sink, tangent_drag, radial_gather, transport, relaxation;
 double recoverable_sink;
};
// Independent gains for the existing scalar response channels.
// These are artistic coefficients, not physical force units.
struct ToolProfile {
 double deposit=0., sink=0., drag_flow=0., drag_adhesion=0.,
        gather=0., transport=0., relaxation=0.;
};
inline ToolProfile tool_profile(Action a) {
 switch(a){
 case Action::Build: return {1,0,0,0,0,1,0};
 case Action::Push: return {0,0,1,0,0,1,0};
 case Action::Smear: return {0,0,0,1,0,.25,0};
 case Action::Gather: return {0,0,0,0,1,1,0};
 case Action::Press: return {0,1,0,0,0,1,0};
 case Action::Compress: return {0,1,0,0,0,.5,0};
 case Action::Compact: return {0,1.5,0,0,0,.1,0};
 case Action::Melt: return {0,0,0,0,0,0,1};
 }
 throw std::invalid_argument("action");
}
inline Target target_from_response(const ToolProfile& t,const Profile& p,const Intent& i,const Response& r) {
 for(double v:{t.deposit,t.sink,t.drag_flow,t.drag_adhesion,t.gather,t.transport,t.relaxation})
  if(!std::isfinite(v)||v<0.||v>2.)throw std::invalid_argument("tool gain");
 if(!std::isfinite(i.native_deposit)||!std::isfinite(i.dose_length)||i.dose_length<0)
  throw std::invalid_argument("invalid intent");
 validate_profile(p);
 if(!std::isfinite(i.compaction))throw std::invalid_argument("invalid compaction");
 const double d=i.dose_length;
 Target out{};
 // Native deposition is already weighted by native pressure and falloff.
 out.normal_deposit=t.deposit*i.native_deposit*p.deposit/
     (1.+p.hardening*std::clamp(i.compaction,0.,1.));
 out.axial_sink=t.sink*d*r.sink;
 out.recoverable_sink=t.sink*d*r.elastic_sink;
 out.tangent_drag=t.drag_flow*d*r.transport+t.drag_adhesion*d*r.drag;
 out.radial_gather=t.gather*d*r.drag;
 out.transport=t.transport*d*r.transport;
 out.relaxation=t.relaxation*d*r.transport;
 for(double v:{out.normal_deposit,out.axial_sink,out.recoverable_sink,out.tangent_drag,
               out.radial_gather,out.transport,out.relaxation})
  if(!std::isfinite(v))throw std::invalid_argument("nonfinite tool target");
 return out;
}
inline Target target(const ToolProfile& t,const Profile& p,const Intent& i) {
 return target_from_response(t,p,i,evaluate(p,i.pressure,i.compaction,i.grain_alignment));
}
// Keep legacy entry point and action-specific geometry dispatch unchanged.
inline Target target(Action a,Material m,const Intent& i) {
 return target(tool_profile(a),profile(m),i);
}
}
