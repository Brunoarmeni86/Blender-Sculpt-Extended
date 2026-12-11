/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "DNA_brush_types.h"
#include "historical/d13_smooth_recovery.hh"
#include <cstdlib>
#include <cstring>

namespace blender::ed::sculpt_paint::stable01_smooth_policy {
namespace recovery = sculpt_physics::smooth_recovery_d13;
inline bool flag(const char *name)
{
  const char *v=std::getenv(name);
  return v && std::strcmp(v,"1")==0;
}
/* Per-brush selection is authoritative. Old global dispatch is deliberately
 * isolated behind an additional migration/test flag. Native Smooth stays
 * native even if legacy CUDA environment variables are present. */
inline recovery::Policy selected(const Brush &brush)
{
  if (brush.sculpt_brush_type!=SCULPT_BRUSH_TYPE_SMOOTH ||
      brush.smooth_deform_type!=BRUSH_SMOOTH_DEFORM_LAPLACIAN)
    return recovery::parse("native");
  switch (brush.stable01_smooth_solver) {
    case BRUSH_STABLE01_SMOOTH_CLASSIC:return recovery::Policy::Classic;
    case BRUSH_STABLE01_SMOOTH_A3:return recovery::Policy::Original;
    case BRUSH_STABLE01_SMOOTH_NATIVE:break;
    default:return recovery::parse("native");
  }
  if (!flag("BLENDER_STABLE01_SMOOTH_LEGACY_GLOBAL") ||
      !flag("BLENDER_SCULPT_GPU_SMOOTH_A1")) return recovery::parse("native");
  const char *mode=std::getenv("BLENDER_SCULPT_GPU_SMOOTH_MODE");
  if (!mode || (std::strcmp(mode,"strong")!=0 && std::strcmp(mode,"dense")!=0))
    return recovery::parse("native");
  const char *p=std::getenv("BLENDER_SCULPT_D13_SMOOTH_RECOVERY");
  return p?recovery::parse(p):recovery::Policy::Classic;
}
inline bool requested(const Brush &brush)
{
  const auto p=selected(brush);
  return p==recovery::Policy::Classic || p==recovery::Policy::Original;
}
}
