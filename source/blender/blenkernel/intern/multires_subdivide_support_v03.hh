/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <opensubdiv/far/patchTable.h>
#include <opensubdiv/far/primvarRefiner.h>
#include <opensubdiv/far/stencilTable.h>
#include <vector>
#include <cstdint>
#include <cstddef>

/* Conservative dependency propagation. OR nonzero-weight contributions without
 * arithmetic cancellation, then include every affected patch's complete face.
 * This includes dependencies of positions AND derivatives at arbitrary UVs. */
namespace blender::multires_subdivide_support_v03 {
struct Influence {
  unsigned char hit = 0;
  void Clear(void * = nullptr) { hit = 0; }
  void AddWithWeight(const Influence &source, const float weight)
  {
    if (weight != 0.0f && source.hit) {
      hit = 1;
    }
  }
};
/* V10-B: optional bounded scratch; never retain a previous layer's
 * influence values. The same initialization is used on every call. */
struct ScratchV10 {
  std::vector<Influence> coarse;
  std::vector<Influence> refined;
  void clear()
  {
    std::vector<Influence>().swap(coarse);
    std::vector<Influence>().swap(refined);
  }
  std::size_t retained_bytes() const
  {
    return (coarse.capacity() + refined.capacity()) * sizeof(Influence);
  }
};
inline bool detect(const OpenSubdiv::Far::TopologyRefiner &refiner,
                   const OpenSubdiv::Far::PatchTable &patches,
                   const std::vector<unsigned char> &changed,
                   std::vector<unsigned char> &affected,
                   ScratchV10 *scratch = nullptr)
{
  const int base_count = refiner.GetLevel(0).GetNumVertices();
  if (int(changed.size()) != base_count) {
    return false;
  }
  const int refined_count = refiner.GetNumVerticesTotal() - base_count;
  if (refined_count < 0) {
    return false;
  }
  /* If the requested storage is too large, preserve the original local
   * route rather than retaining unbounded memory in the transaction. */
  constexpr uint64_t budget = uint64_t(32) * 1024 * 1024;
  const int local_count = patches.GetNumLocalPoints();
  if (local_count < 0 || base_count < 0) {
    return false;
  }
  const int64_t total_refined = int64_t(refined_count) + local_count;
  if (total_refined > INT32_MAX || int64_t(base_count) + total_refined > INT32_MAX) {
    return false;
  }
  const uint64_t bytes = (uint64_t(base_count) + uint64_t(total_refined)) * sizeof(Influence);
  ScratchV10 local;
  if (scratch && bytes > budget) {
    scratch->clear();
    scratch = nullptr;
  }
  ScratchV10 &requested = scratch ? *scratch : local;
  requested.coarse.assign(base_count, Influence{});
  requested.refined.assign(std::size_t(total_refined), Influence{});
  if (scratch && scratch->retained_bytes() > budget) {
    local.coarse.swap(scratch->coarse);
    local.refined.swap(scratch->refined);
    scratch = nullptr;
  }
  ScratchV10 &storage = scratch ? *scratch : local;
  auto &coarse = storage.coarse;
  auto &refined = storage.refined;
  for (int i = 0; i < base_count; ++i) {
    coarse[i].hit = changed[i] != 0;
  }
  OpenSubdiv::Far::PrimvarRefiner interpolation(refiner);
  const Influence *source = coarse.data();
  Influence *target = refined.data();
  for (int level = 1; level < refiner.GetNumLevels(); ++level) {
    interpolation.Interpolate(level, source, target);
    source = target;
    target += refiner.GetLevel(level).GetNumVertices();
  }
  if (patches.GetNumLocalPoints()) {
    patches.GetLocalPointStencilTable()->UpdateValues(coarse.data(), base_count,
                                                      refined.data(),
                                                      refined.data() + refined_count);
  }
  affected.assign(refiner.GetLevel(0).GetNumFaces(), 0);
  for (int array = 0; array < patches.GetNumPatchArrays(); ++array) {
    for (int patch = 0; patch < patches.GetNumPatches(array); ++patch) {
      const auto ids = patches.GetPatchVertices(array, patch);
      for (int i = 0; i < ids.size(); ++i) {
        const int id = ids[i];
        if (id < 0 || id >= base_count + int(refined.size())) {
          return false;
        }
        const bool hit = id < base_count ? coarse[id].hit : refined[id - base_count].hit;
        if (hit) {
          const int face = patches.GetPatchParam(array, patch).GetFaceId();
          if (face < 0 || face >= int(affected.size())) {
            return false; /* This entry point deliberately accepts all-quad reshape topology. */
          }
          affected[face] = 1;
          break;
        }
      }
    }
  }
  return true;
}
}  // namespace blender::multires_subdivide_support_v03
