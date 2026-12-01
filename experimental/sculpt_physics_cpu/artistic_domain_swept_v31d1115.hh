#pragma once
#include "artistic_domain_v31d1115.hh"
#include "artistic_swept_v31d1111.hh"
namespace sculpt_physics::artistic_v31d1110 {
struct DomainSweptProposal {
 std::uint64_t revision,generation;
 Material material;
 double radius;
 std::vector<VertexId> ids;
 std::vector<Vec3> motion;
};
// Stage domain refresh on a copy: failed geometry evaluation leaves history intact.
inline DomainSweptProposal domain_swept_propose(StrokeDomain& domain,
 std::uint64_t revision,const h::Patch& patch,
 const std::vector<DomainVertex>& vertices,Action action,Material material,
 const std::vector<double>& native_deposit,const std::vector<std::size_t>& seeds,
 Vec3 start,Vec3 end,Vec3 axis,double radius,double reach,double seconds,
 double p0,double p1,double dwell_speed,const std::vector<double>& visibility,
 const std::vector<double>& permission){
 if(vertices.size()!=patch.p.size())throw std::invalid_argument("domain patch shape");
 auto staged=domain;
 staged.refresh(revision,vertices);
 std::vector<double> compaction;
 std::vector<VertexId> ids;
 for(const auto& v:vertices){
  ids.push_back(v.id);compaction.push_back(staged.compaction(v.id));
 }
 auto motion=swept_geometry_target(patch,action,material,native_deposit,
  compaction,seeds,start,end,axis,radius,reach,seconds,p0,p1,dwell_speed,
  visibility,permission);
 domain=std::move(staged);
 return {revision,domain.generation(),material,radius,std::move(ids),std::move(motion)};
}
// Host reports actual accepted inward motion, not the requested displacement.
// Geometry transaction and proposal freshness remain host responsibilities.
inline void domain_swept_accept(StrokeDomain& domain,const DomainSweptProposal& proposal,
 const std::vector<double>& inward){
 if(proposal.generation!=domain.generation())throw std::invalid_argument("stale swept proposal");
 if(inward.size()!=proposal.ids.size())throw std::invalid_argument("accepted shape");
 std::vector<AcceptedDose> doses;
 for(std::size_t i=0;i<inward.size();++i){
  if(!std::isfinite(inward[i])||inward[i]<0)throw std::invalid_argument("accepted inward");
  if(inward[i]>0)doses.push_back({proposal.ids[i],inward[i]});
 }
 domain.accept(proposal.revision,profile(proposal.material),proposal.radius,doses);
}
}
