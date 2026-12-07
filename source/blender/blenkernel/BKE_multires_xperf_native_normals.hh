/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BLI_math_vector.h"
#include "BLI_math_vector_types.hh"

namespace blender::bke::xperf {
/* One native-order producer for the existing CCG shadow and Draw
 * verification consumers. No storage, revision, or read-lease authority. */
inline float3 native_quad_normal(const float3 &a,const float3 &b,
                                 const float3 &c,const float3 &d)
{
  float3 n;
  normal_quad_v3(n,a,b,c,d);
  return n;
}
inline float3 native_average_four(const float3 &a,const float3 &b,
                                  const float3 &c,const float3 &d)
{
  float3 n(0.0f);
  add_v3_v3(n,a);
  add_v3_v3(n,b);
  add_v3_v3(n,c);
  add_v3_v3(n,d);
  mul_v3_fl(n,0.25f);
  return n;
}
}  // namespace blender::bke::xperf
