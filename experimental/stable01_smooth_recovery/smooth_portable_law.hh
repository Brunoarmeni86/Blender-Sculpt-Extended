/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cmath>

#if defined(__CUDACC__) || defined(__HIPCC__)
#  define BSE_HD __host__ __device__ inline
#else
#  define BSE_HD inline
#endif
namespace stable01_smooth::portable {
struct Vec {float x,y,z;};
BSE_HD Vec add(Vec a,Vec b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
BSE_HD Vec sub(Vec a,Vec b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
BSE_HD Vec mul(Vec a,float s){return {a.x*s,a.y*s,a.z*s};}
BSE_HD Vec div(Vec a,float s){return {a.x/s,a.y/s,a.z/s};}
BSE_HD float length(Vec a){return sqrtf(a.x*a.x+a.y*a.y+a.z*a.z);}
BSE_HD float clamp(float a,float lo,float hi){return a<lo?lo:a>hi?hi:a;}
/* One independent Jacobi gather. Caller provides separate output and
 * schedules a scatter barrier. Mirrors historical modes 0 and 4 only;
 * cross-compiler numerical equivalence must be measured, not assumed. */
BSE_HD Vec laplacian(const Vec *positions,const int *offsets,const int *neighbors,
                     int vertex,float weight,int mode,float scale,float reference_edge)
{
  const Vec p=positions[vertex];
  Vec average{0,0,0},far{0,0,0};
  float edge_sum=0;
  const int begin=offsets[vertex],end=offsets[vertex+1],count=end-begin;
  if (!count) return p;
  int far_count=0;
  for (int j=begin;j<end;++j) {
    const int v=neighbors[j];
    const Vec q=positions[v];
    average=add(average,q);
    edge_sum+=length(sub(q,p));
    if (mode==4) {
      for (int k=offsets[v];k<offsets[v+1];++k) {
        const int u=neighbors[k];
        if (u!=vertex) {far=add(far,positions[u]);++far_count;}
      }
    }
  }
  average=div(average,float(count));
  const float valence=sqrtf(6.0f/float(count));
  const float edge=edge_sum/float(count);
  const float density=clamp(reference_edge/(edge>1.0e-12f?edge:1.0e-12f),0.5f,2.0f);
  const float factor=clamp(weight*valence*density,0.0f,1.0f);
  Vec delta=sub(average,p);
  if (mode==4 && far_count>0)
    delta=sub(add(mul(average,0.25f),mul(div(far,float(far_count)),0.75f)),p);
  return add(p,mul(mul(delta,factor),scale));
}
}
#undef BSE_HD
