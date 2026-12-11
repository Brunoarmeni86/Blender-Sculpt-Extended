/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "smooth_portable_law.hh"
using stable01_smooth::portable::Vec;
/* Compile separately with nvcc or HIP compiler. The host must validate
 * input, keep the same stream, and synchronize before native publication.
 * This TU is a kernel compile probe, not a Blender runtime backend. */
extern "C" __global__ void bse_smooth_gather(const Vec *positions,
                                            const int *offsets,const int *neighbors,
                                            const int *active,const float *weights,
                                            int count,int mode,float scale,float edge,Vec *out)
{
  const int i=int(blockIdx.x*blockDim.x+threadIdx.x);
  if(i<count)out[i]=stable01_smooth::portable::laplacian(
      positions,offsets,neighbors,active[i],weights[i],mode,scale,edge);
}
extern "C" __global__ void bse_smooth_scatter(const int *active,const Vec *out,int count,Vec *positions)
{
  const int i=int(blockIdx.x*blockDim.x+threadIdx.x);
  if(i<count)positions[active[i]]=out[i];
}
