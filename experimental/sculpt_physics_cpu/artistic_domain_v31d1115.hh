#pragma once
#include "artistic_material_v31d1110.hh"
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <unordered_set>
namespace sculpt_physics::artistic_v31d1110 {
using VertexId=std::uint64_t;
struct DomainVertex { VertexId id; double compaction; };
struct AcceptedDose { VertexId id; double inward; };
class StrokeDomain {
 std::uint64_t revision_;
 std::size_t budget_;
 std::uint64_t generation_=0;
 std::unordered_map<VertexId,double> state_;
 std::unordered_set<VertexId> active_;
 public:
 explicit StrokeDomain(std::uint64_t revision,std::size_t budget=65536):
  revision_(revision),budget_(budget){}
 // Host supplies stable IDs and current contact candidates, not array offsets.
 // Initial values are read only for newly encountered IDs.
 void refresh(std::uint64_t revision,const std::vector<DomainVertex>& candidates){
  if(revision!=revision_)throw std::invalid_argument("domain revision");
  if(candidates.size()>budget_)throw std::invalid_argument("domain budget");
  auto next=state_;
  std::unordered_set<VertexId> active;
  for(const auto& v:candidates){
   if(!std::isfinite(v.compaction)||v.compaction<0||v.compaction>1||
      !active.insert(v.id).second)throw std::invalid_argument("domain candidate");
   next.emplace(v.id,v.compaction);
   if(next.size()>budget_)throw std::invalid_argument("domain history budget");
  }
  state_.swap(next);active_.swap(active);++generation_;
 }
 std::uint64_t generation()const{return generation_;}
 double compaction(VertexId id)const{return state_.at(id);}
 bool active(VertexId id)const{return active_.count(id)!=0;}
 std::size_t history_size()const{return state_.size();}
 // Only accepted writer displacement may advance history. Validate entire
 // batch before publishing; caller owns geometry transaction and Undo.
 void accept(std::uint64_t revision,const Profile& p,double radius,
             const std::vector<AcceptedDose>& doses){
  if(revision!=revision_)throw std::invalid_argument("domain revision");
  validate_profile(p);
  if(!std::isfinite(radius)||radius<=0)throw std::invalid_argument("domain radius");
  std::unordered_map<VertexId,double> staged;
  for(const auto& d:doses){
   if(!active(d.id)||staged.count(d.id))throw std::invalid_argument("domain dose ID");
   staged.emplace(d.id,compaction_after_write(p,state_.at(d.id),d.inward,radius));
  }
  for(const auto& v:staged)state_.at(v.first)=v.second;
  ++generation_;
 }
};
}
