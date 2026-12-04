// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* VB01-A: reference four-sample gather for the automatic virtual baker.
 * Read-only, full-resolution stitched source. No native runtime integration.
 * Source lifetime/immutable generation must be guaranteed by caller. */
#include "vme_stitched_query.hh"

namespace vme {
struct BakeStencil {
  std::array<Sample,4> sample;
  std::array<float,4> weight;
};
inline std::optional<BakeStencil> bake_stencil(const Layout &l,U64 grid,float u,float v)
{
  if(grid>=l.grids() || !std::isfinite(u) || !std::isfinite(v) ||
     u<0.f || u>1.f || v<0.f || v>1.f) return {};
  const float x=u*float(l.cells()),y=v*float(l.cells());
  const unsigned x0=unsigned(x),y0=unsigned(y);
  const unsigned x1=std::min(x0+1,l.cells()),y1=std::min(y0+1,l.cells());
  const float s=x-float(x0),t=y-float(y0);
  // Same ordering as multires_bake.cc Grid::sample / interp_bilinear_quad.
  return BakeStencil{{Sample{grid,x0,y0},Sample{grid,x1,y0},
                      Sample{grid,x1,y1},Sample{grid,x0,y1}},
                     {(1.f-s)*(1.f-t),s*(1.f-t),s*t,(1.f-s)*t}};
}
struct BakeSampleResult {Status status;unsigned reads;std::optional<Surface> surface;};
inline float bake_interp(float a,float b,float c,float d,const std::array<float,4> &w)
{
  // Preserve left-associated expression; compiler FP mode matters.
  return a*w[0]+b*w[1]+c*w[2]+d*w[3];
}
template<class Source,class Cancel>
BakeSampleResult bake_sample(const Layout &l,U64 grid,float u,float v,Binding expected,
                             Source &source,Cancel cancelled)
{
  const auto stencil=bake_stencil(l,grid,u,v);
  if(!stencil || !expected.valid() || expected.level!=l.level())
    return {Status::invalid,0,{}};
  unsigned reads=0;
  try {
    std::array<Surface,4> values{};
    for(unsigned i=0;i<4;++i){
      if(cancelled())return {Status::cancelled,reads,{}};
      if(!(source.binding()==expected))return {Status::stale,reads,{}};
      const Sample s=stencil->sample[i];
      bool found=false;
      for(unsigned j=0;j<i;++j){
        const Sample p=stencil->sample[j];
        if(s.grid==p.grid && s.x==p.x && s.y==p.y){
          values[i]=values[j];found=true;break;
        }
      }
      if(!found){
        ++reads;
        if(!source.read(s,values[i]))return {Status::evaluator_refused,reads,{}};
        checked(values[i]);
      }
    }
    const auto &w=stencil->weight;
    Surface out{};
    for(unsigned c=0;c<3;++c){
      out.position[c]=bake_interp(values[0].position[c],values[1].position[c],
                                  values[2].position[c],values[3].position[c],w);
      out.normal[c]=bake_interp(values[0].normal[c],values[1].normal[c],
                                values[2].normal[c],values[3].normal[c],w);
    }
    out.mask=bake_interp(values[0].mask,values[1].mask,values[2].mask,values[3].mask,w);
    checked(out);
    if(cancelled())return {Status::cancelled,reads,{}};
    if(!(source.binding()==expected))return {Status::stale,reads,{}};
    // Normal normalization and tangent conversion remain the baker's job.
    return {Status::ok,reads,out};
  }
  catch(Status s){return {s,reads,{}};}
  catch(const std::bad_alloc &){return {Status::allocation_failed,reads,{}};}
  catch(const std::length_error &){return {Status::allocation_failed,reads,{}};}
}
} // namespace vme
