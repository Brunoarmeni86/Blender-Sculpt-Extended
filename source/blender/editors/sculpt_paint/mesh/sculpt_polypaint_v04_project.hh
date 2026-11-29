/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#  include <emmintrin.h>
#  define PP07C_HAS_SSE2 1
#endif
namespace blender::ed::sculpt_paint::color::color_project_v04 {
struct Bounds { int x0,y0,x1,y1; };
template<class Delta>
bool affected_bounds(int high,int low,const Delta &delta,Bounds &bounds,bool tight_direct=false)
{
 if(low<2||low>46340||high<low||high>46340||(high-1)%(low-1)||delta.empty())return false;
 int min_x=low-1,min_y=low-1,max_x=0,max_y=0;
 for(const auto &point:delta){
  if(point.first<0||point.first>=low*low)return false;
  for(float value:point.second)if(!std::isfinite(value))return false;
  const int x=point.first%low,y=point.first/low;
  min_x=std::min(min_x,x);min_y=std::min(min_y,y);
  max_x=std::max(max_x,x);max_y=std::max(max_y,y);
 }
 const int ratio=(high-1)/(low-1);
 const int margin=tight_direct&&high==low?0:1;
 bounds={std::max(0,(min_x-margin)*ratio),std::max(0,(min_y-margin)*ratio),
         std::min(high-1,(max_x+margin)*ratio),std::min(high-1,(max_y+margin)*ratio)};
 return true;
}
/* Apply an already computed delta without changing zero/protected bit patterns. */
inline bool apply_delta(const float before[4],const double change[4],double protection,
                        int channels,float out[4])
{
 if(channels<3||channels>4||!std::isfinite(protection)||protection<0||protection>1)return false;
 for(int c=0;c<4;c++){
  if(!std::isfinite(before[c]))return false;
  out[c]=before[c];
  if(c>=channels||protection==1)continue;
  if(!std::isfinite(change[c]))return false;
  if(change[c]!=0)out[c]=float(double(before[c])+change[c]*(1-protection));
  if(!std::isfinite(out[c]))return false;
 }
 return true;
}
/* PP07B: warm, unhidden equal-level master. Each task owns its output patch.
 * Validate the same staged source pixels, then apply identical delta arithmetic. */
template<class Delta>
bool stage_direct_patch(const float (*source)[4],int side,const Bounds &b,
                        const Delta &delta,float (*out)[4])
{
 if(!source||!out||side<2||side>46340||b.x0<0||b.y0<0||b.x1>=side||b.y1>=side||
    b.x1<b.x0||b.y1<b.y0)return false;
 const int width=b.x1-b.x0+1,height=b.y1-b.y0+1;
 for(int y=0;y<height;++y){
  const auto *row=source+size_t(b.y0+y)*side+b.x0;
  auto *dst=out+size_t(y)*width;
  std::memcpy(dst,row,size_t(width)*sizeof(float[4]));
  for(int x=0;x<width;++x)for(float value:dst[x])if(!std::isfinite(value))return false;
 }
 for(const auto &point:delta){
  if(point.first<0||point.first>=side*side)return false;
  const int x=point.first%side,y=point.first/side;
  if(x<b.x0||x>b.x1||y<b.y0||y>b.y1)return false;
  float *pixel=out[size_t(y-b.y0)*width+x-b.x0];
  const double change[4]={double(point.second[0]),double(point.second[1]),double(point.second[2]),double(point.second[3])};
  if(!apply_delta(pixel,change,0.0,4,pixel))return false;
 }
 return true;
}
/* PP07C: direct master projection, with the same double intermediate and
 * zero-delta bit preservation as apply_delta. SSE2 does not use FMA. */
inline bool apply_direct_rgba(const float before[4],const float delta[4],float out[4],bool simd)
{
 for(int c=0;c<4;++c)if(!std::isfinite(before[c])||!std::isfinite(delta[c]))return false;
#if defined(PP07C_HAS_SSE2)
 if(simd){
  const __m128 b=_mm_loadu_ps(before),d=_mm_loadu_ps(delta);
  const __m128 lo=_mm_cvtpd_ps(_mm_add_pd(_mm_cvtps_pd(b),_mm_cvtps_pd(d)));
  const __m128 bh=_mm_movehl_ps(b,b),dh=_mm_movehl_ps(d,d);
  const __m128 hi=_mm_cvtpd_ps(_mm_add_pd(_mm_cvtps_pd(bh),_mm_cvtps_pd(dh)));
  const __m128 sum=_mm_movelh_ps(lo,hi),zero=_mm_cmpeq_ps(d,_mm_setzero_ps());
  _mm_storeu_ps(out,_mm_or_ps(_mm_and_ps(zero,b),_mm_andnot_ps(zero,sum)));
  for(int c=0;c<4;++c)if(!std::isfinite(out[c]))return false;
  return true;
 }
#else
 (void)simd;
#endif
 const double change[4]={double(delta[0]),double(delta[1]),double(delta[2]),double(delta[3])};
 return apply_delta(before,change,0.,4,out);
}
/* Validate the same ROI as the reference patch, but replace each local delta
 * with its final RGBA value. No patch allocation and no writes to the live
 * master until the caller has validated every grid and captured Undo. */
template<class Delta>
bool prepare_direct_values(const float (*source)[4],int side,const Bounds &b,
                           Delta &delta,bool simd)
{
 if(!source||side<2||side>46340||b.x0<0||b.y0<0||b.x1>=side||b.y1>=side||
    b.x1<b.x0||b.y1<b.y0)return false;
 for(int y=b.y0;y<=b.y1;++y)for(int x=b.x0;x<=b.x1;++x)
  for(float value:source[size_t(y)*side+x])if(!std::isfinite(value))return false;
 for(auto &point:delta){
  if(point.first<0||point.first>=side*side)return false;
  const int x=point.first%side,y=point.first/side;
  if(x<b.x0||x>b.x1||y<b.y0||y>b.y1)return false;
  float out[4];
  if(!apply_direct_rgba(source[point.first],point.second.data(),out,simd))return false;
  std::memcpy(point.second.data(),out,sizeof(out));
 }
 return true;
}
/* Interpolate immutable DELTAS once. Keep the original high-frequency residual.
 * Caller stages the complete output before publishing any live grid. */
template<class Delta>
bool sample(const float before[4],int high_side,int low_side,int x,int y,
            const Delta &delta,double protection,int channels,float out[4])
{
 if(low_side<2||low_side>46340||high_side<low_side||high_side>46340||(high_side-1)%(low_side-1)||
    x<0||y<0||x>=high_side||y>=high_side||channels<3||channels>4||
    !std::isfinite(protection)||protection<0||protection>1)return false;
 const int ratio=(high_side-1)/(low_side-1);
 const int lx=std::min(x/ratio,low_side-2),ly=std::min(y/ratio,low_side-2);
 const double a=double(x-lx*ratio)/ratio,b=double(y-ly*ratio)/ratio;
 const int indices[4]={ly*low_side+lx,ly*low_side+lx+1,
                       (ly+1)*low_side+lx,(ly+1)*low_side+lx+1};
 const double weights[4]={(1-a)*(1-b),a*(1-b),(1-a)*b,a*b};
 double change[4]={};
 if(protection!=1){
  for(int k=0;k<4;k++){
   auto it=delta.find(indices[k]);
   if(it!=delta.end())for(int c=0;c<channels;c++)change[c]+=double(it->second[c])*weights[k];
  }
 }
 return apply_delta(before,change,protection,channels,out);
}
}
#if defined(PP07C_HAS_SSE2)
#  undef PP07C_HAS_SSE2
#endif
