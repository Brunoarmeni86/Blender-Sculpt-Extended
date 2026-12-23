/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "BKE_subdiv.hh"

#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"

#include "BLI_listbase.h"
#include "BLI_math_matrix.h"
#include "BLI_math_matrix.hh"
#include "BLI_math_vector.h"
#include "BLI_offset_indices.hh"
#include "BLI_time.h"
#include "BLI_vector.hh"

#include "BKE_customdata.hh"
#include "BKE_lib_id.hh"
#include "BKE_mesh.h"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_reader_census_stable01.hh"
#include "BKE_subdiv_eval.hh"

#include "MEM_guardedalloc.h"
#include "multires_shared_page_v00.hh"
#include "multires_high_snapshot_intern.hh"
#include "multires_native_high_owner_v02.hh"

namespace blender::bke::subdiv {

struct PolyCornerIndex {
  int face_index;
  int corner;
};

struct RC2CageRelease {
  void operator()(Mesh *mesh) const noexcept { BKE_id_free(nullptr,mesh); }
};
/* Native typed backing for the already qualified immutable-page model.
 * These allocations belong exclusively to diagnostic reader snapshots,
 * NEVER to the original Mesh/modifier. Each private directory owns a
 * lease, not the underlying MEM allocation. No master writer sees it. */
struct RC2HighPageLease {
  int uid=0, corner=0, level=0, samples=0;
  MDisps *slot=nullptr;
  multires_layers::SharedDisplacementPage owner;
  bool shared=false;
  bool interned=false;
};
struct RC2LayerSnapshotRelease {
  std::vector<RC2HighPageLease> pages;
  MultiresOwnedHighStatsRC2 stats;
  bool leased=false;
  /* Built before publication; teardown never allocates or dereferences
   * cached descriptor addresses. The private layer directory must remain
   * structurally valid throughout its lifetime. */
  multires_layers::RetainedHighAddressIndex retained_addresses;
  /* H07: attached bindings follow the private layer's native lifetime.
   * The retained address index still handles the legacy lease-only path. */

  void unlink_private_high(MultiresModifierData &mmd) noexcept
  {
    for (auto &layer : mmd.sculpt_layers) {
      if (layer.high_owner_runtime || !layer.disps) {
        /* clear() retires attached owners itself, before descriptor release. */
        continue;
      }
      for (int i = 0; i < layer.grids_num; ++i) {
        auto &slot = layer.disps[i];
        retained_addresses.unlink(slot.disps);
      }
    }
    for (auto &page : pages) {
      page.slot = nullptr;
    }
  }

  void operator()(MultiresModifierData *mmd) noexcept
  {
    /* Legacy mirrors must be unlinked; attached mirrors are retired by clear(). */
    unlink_private_high(*mmd);
    multires_layers::clear(*mmd);
    MEM_delete(mmd);
    pages.clear();
  }
};

static uint64_t rc2_high_key(int uid,int corner)
{
  return (uint64_t(uint32_t(uid))<<32)|uint32_t(corner);
}

/* Build all leases before installing any native pointer. Only the exact
 * UID/Corner ID/level/extent/content match of a previous private lease
 * permits sharing. Initial generations allocate their own immutable High.
 * Axis/Low and all companion payloads still use the existing deep copy. */
static bool rc2_high_refuse(const char *stage,const char *reason,
                            int uid=0,int corner=0,int level=0,int samples=0)
{
  std::printf("[STABLE01_RC2_HIGH_REFUSED] stage=%s reason=%s uid=%d corner=%d "
              "level=%d samples=%d authority=0\n",stage,reason,uid,corner,level,samples);
  std::fflush(stdout);
  return false;
}

static bool rc2_prepare_high_leases(const MultiresModifierData &src,
                                   const RC2LayerSnapshotRelease *previous,
                                   RC2LayerSnapshotRelease &out,
                                   const bool legacy_content)
{
  const char *intern_env = std::getenv("BSE_RC2_HIGH_INTERN");
  const bool intern = intern_env && std::strcmp(intern_env, "1") == 0;
  multires_layers::resident_high::HighSnapshotInternIndex intern_index;
  if (!src.sculpt_corner_ids || src.sculpt_corner_ids_num<=0 ||
      MEM_allocN_len(src.sculpt_corner_ids)<size_t(src.sculpt_corner_ids_num)*sizeof(int))
    return rc2_high_refuse("prepare","corner_extent");
  std::unordered_map<uint64_t,const RC2HighPageLease *> old;
  std::unordered_multimap<int,const RC2HighPageLease *> legacy;
  if (previous && previous->leased) {
    old.reserve(previous->pages.size());
    for (const auto &p:previous->pages) {
      if (!p.slot || !p.owner.data() || p.slot->disps!=p.owner.data() || p.uid<0 ||
          p.corner<=0 || p.level<1 || p.level>9 || p.samples<=0 ||
          p.slot->level!=p.level || p.slot->totdisp!=p.samples ||
          p.owner.size()!=p.samples ||
          uint64_t(p.samples)!=uint64_t(grid_size_from_level(p.level))*
                                  uint64_t(grid_size_from_level(p.level)))
        return rc2_high_refuse("prepare","prior_slot",p.uid,p.corner,p.level,p.samples);
      /* UID zero is NOT a persistent identity. In the lean fixture only,
       * allow content interning among earlier private zero-UID leases at
       * the same corner. Directory entries and layer semantics are still
       * copied separately; never infer a layer match or assign a UID. */
      if (p.uid>0 && !old.emplace(rc2_high_key(p.uid,p.corner),&p).second)
        return rc2_high_refuse("prepare","prior_duplicate",p.uid,p.corner,p.level,p.samples);
      if (p.uid==0 && legacy_content) legacy.emplace(p.corner,&p);
    }
  }
  std::unordered_set<uint64_t> seen;
  for (const auto &layer:src.sculpt_layers) {
    if (layer.sculpt_uid<0)
      return rc2_high_refuse("prepare","negative_uid",layer.sculpt_uid);
    if (!layer.disps) continue;
    if (layer.grids_num!=src.sculpt_corner_ids_num ||
        MEM_allocN_len(layer.disps)<size_t(layer.grids_num)*sizeof(MDisps))
      return rc2_high_refuse("prepare","directory_extent",layer.sculpt_uid,0,layer.level,layer.grids_num);
    std::unordered_set<int> local_corners;
    for (int g=0;g<layer.grids_num;++g) {
      const auto &native=layer.disps[g];
      const int corner=src.sculpt_corner_ids[g];
      const auto key=rc2_high_key(layer.sculpt_uid,corner);
      if (corner<=0 || !local_corners.insert(corner).second ||
          (layer.sculpt_uid>0 && !seen.insert(key).second))
        return rc2_high_refuse("prepare","identity",layer.sculpt_uid,corner,native.level,native.totdisp);
      if (!native.disps) continue;
      if (native.level<1 || native.level>9 || native.level!=layer.level ||
          native.totdisp<=0)
        return rc2_high_refuse("prepare","level",layer.sculpt_uid,corner,native.level,native.totdisp);
      const uint64_t side=grid_size_from_level(native.level);
      if (uint64_t(native.totdisp)!=side*side)
        return rc2_high_refuse("prepare","area",layer.sculpt_uid,corner,native.level,native.totdisp);
      const uint64_t bytes=uint64_t(native.totdisp)*sizeof(float[3]);
      if (MEM_allocN_len(native.disps)<bytes)
        return rc2_high_refuse("prepare","page_extent",layer.sculpt_uid,corner,native.level,native.totdisp);
      RC2HighPageLease next;
      next.uid=layer.sculpt_uid;next.corner=corner;next.level=native.level;
      next.samples=native.totdisp;
      const auto found=layer.sculpt_uid>0?old.find(key):old.end();
      if (found!=old.end()) {
        const auto &p=*found->second;
        if (p.owner.data()==native.disps)
          return rc2_high_refuse("prepare","master_alias",layer.sculpt_uid,corner,native.level,native.totdisp);
        if (p.level==next.level && p.samples==next.samples &&
            p.owner.size()==next.samples &&
            std::memcmp(p.owner.data(),native.disps,bytes)==0) {
          next.owner=p.owner;
          next.shared=true;
        }
      }
      if (!next.owner.data() && layer.sculpt_uid==0 && legacy_content) {
        const auto range=legacy.equal_range(corner);
        for (auto it=range.first;it!=range.second;++it) {
          const auto &p=*it->second;
          if (p.owner.data()==native.disps)
            return rc2_high_refuse("prepare","legacy_master_alias",0,corner,native.level,native.totdisp);
          if (p.level==next.level && p.samples==next.samples &&
              p.owner.size()==next.samples &&
              std::memcmp(p.owner.data(),native.disps,bytes)==0) {
            next.owner=p.owner;
            next.shared=true;
            ++out.stats.legacy_shared_pages;
            out.stats.legacy_shared_bytes+=bytes;
            break;
          }
        }
      }
      /* Only immutable private pages participate. No original/CoE DNA pointer
       * enters the index. Cross-layer/corner interning preserves each descriptor
       * and its metadata; byte equality is verified even for hash collisions.
       * Previous-generation matches retain their historical accounting. */
      uint64_t fingerprint = 0;
      std::optional<size_t> interned_page;
      if (intern) {
        fingerprint = intern_index.fingerprint(native.disps, size_t(bytes));
        interned_page = intern_index.find(fingerprint, native.disps, size_t(bytes));
        if (!next.owner.data() && interned_page) {
          const auto &prior_page = out.pages[*interned_page];
          if (prior_page.level != next.level || prior_page.samples != next.samples ||
              !prior_page.owner.data() || prior_page.owner.data() == native.disps)
            return rc2_high_refuse("prepare","intern_descriptor",next.uid,next.corner,
                                   next.level,next.samples);
          next.owner = prior_page.owner;
          next.shared = true;
          next.interned = true;
          ++out.stats.interned_pages;
          out.stats.interned_bytes += bytes;
        }
      }
      if (!next.owner.data()) {
        next.owner=multires_layers::SharedDisplacementPage::copy_of(native.disps, native.totdisp);
        if (!next.owner.data())
          return rc2_high_refuse("prepare","allocation",layer.sculpt_uid,corner,native.level,native.totdisp);
      }
      if (next.shared) {++out.stats.shared_pages;out.stats.shared_bytes+=bytes;}
      else {++out.stats.copied_pages;out.stats.copied_bytes+=bytes;}
      out.pages.push_back(std::move(next));
      if (intern && !interned_page) {
        intern_index.remember(fingerprint, out.pages.back().owner.data(), size_t(bytes),
                              out.pages.size() - 1);
      }
    }
  }
  out.leased=true;
  return true;
}

static bool rc2_install_high_leases(MultiresModifierData &dst,
                                    const MultiresModifierData &src,
                                    RC2LayerSnapshotRelease &owner)
{
  auto it=src.sculpt_layers.begin();
  size_t page=0;
  for (auto &layer:dst.sculpt_layers) {
    if (it==src.sculpt_layers.end()) return rc2_high_refuse("install","layer_count");
    const auto &from=*it;
    ++it;
    if (layer.sculpt_uid!=from.sculpt_uid || layer.grids_num!=from.grids_num ||
        bool(layer.disps)!=bool(from.disps))
      return rc2_high_refuse("install","layer_descriptor",layer.sculpt_uid);
    if (!layer.disps) continue;
    for (int g=0;g<layer.grids_num;++g) {
      auto &slot=layer.disps[g];
      const auto &native=from.disps[g];
      if (slot.disps || slot.level!=native.level || slot.totdisp!=native.totdisp)
        return rc2_high_refuse("install","grid_descriptor",layer.sculpt_uid,src.sculpt_corner_ids[g],slot.level,slot.totdisp);
      if (!native.disps) continue;
      if (page>=owner.pages.size())
        return rc2_high_refuse("install","page_count",layer.sculpt_uid,src.sculpt_corner_ids[g]);
      auto &lease=owner.pages[page++];
      if (lease.uid!=layer.sculpt_uid || lease.corner!=src.sculpt_corner_ids[g] ||
          lease.level!=slot.level || lease.samples!=slot.totdisp ||
          !lease.owner.data() || lease.owner.size()!=slot.totdisp || lease.slot ||
          lease.owner.data()==native.disps)
        return rc2_high_refuse("install","lease_descriptor",layer.sculpt_uid,src.sculpt_corner_ids[g],slot.level,slot.totdisp);
      /* Validate the entire binding before installing any borrowed pointer. */
    }
  }
  if (it!=src.sculpt_layers.end() || page!=owner.pages.size())
    return rc2_high_refuse("install","final_count");

  owner.retained_addresses.reserve(owner.pages.size());
  for (const auto &lease : owner.pages) {
    owner.retained_addresses.add(lease.owner);
  }
  owner.retained_addresses.finalize();

  /* Optional H07 layer-owned binding, still exclusively a private evaluator
   * route. Ordinary CoE is not admitted. If preparation fails, clear()
   * retires each attached binding before freeing its descriptor. */
  const char *layer_owner_env = std::getenv("BSE_RC2_HIGH_LAYER_OWNER");
  const bool layer_owner = layer_owner_env && std::strcmp(layer_owner_env, "1") == 0;
  if (layer_owner) {
    namespace high = multires_layers::resident_high;
    size_t bound_layers = 0;
    it = src.sculpt_layers.begin();
    page = 0;
    for (auto &layer : dst.sculpt_layers) {
      const auto &from = *it;
      ++it;
      if (!layer.disps) {
        continue;
      }
      std::vector<multires_layers::SharedDisplacementPage> tokens(layer.grids_num);
      for (int g = 0; g < layer.grids_num; ++g) {
        if (from.disps[g].disps) {
          tokens[g] = owner.pages[page++].owner;
        }
      }
      high::NativeHighDirectory directory(0);
      if (!directory.retain_high_snapshot(layer.disps, layer.grids_num, tokens)) {
        return rc2_high_refuse("install", "layer_owner_layout", layer.sculpt_uid);
      }
      if (!high::LayerHighRuntime<MultiresSculptLayer>::bind_reader(layer, std::move(directory))) {
        return rc2_high_refuse("install", "layer_owner_bind", layer.sculpt_uid);
      }
      ++bound_layers;
    }
    BLI_assert(page == owner.pages.size());
    std::printf("[HIGH_COW01_LAYER_OWNER] layers=%zu pages=%zu authority=0\n",
                bound_layers, owner.pages.size());
    std::fflush(stdout);
  }

  /* All descriptor and lease checks succeeded. The destination remains
   * private and must stay excluded from readers until caller publication. */
  it=src.sculpt_layers.begin();
  page=0;
  for (auto &layer:dst.sculpt_layers) {
    const auto &from=*it;
    ++it;
    if (!layer.disps) continue;
    for (int g=0;g<layer.grids_num;++g) {
      if (!from.disps[g].disps) continue;
      auto &lease=owner.pages[page++];
      lease.slot=&layer.disps[g];
      if (layer_owner) {
        BLI_assert(lease.slot->disps == lease.owner.data());
      }
      else {
        lease.slot->disps=const_cast<float (*)[3]>(lease.owner.data());
      }
    }
  }
  BLI_assert(page==owner.pages.size());
  return true;
}

struct HighSampleLayerRelease {
  void operator()(MultiresSculptLayer *layer) const
  {
    if (layer) multires_layers::destroy_detached(*layer);
  }
};

struct MultiresDisplacementData {
  /* Destruction order: release the borrowed vectors/spans first, then
   * the private descriptor stack and cage. Only RC2 corrected fixtures
   * populate these owners; ordinary Multires allocates neither. */
  std::unique_ptr<Mesh,RC2CageRelease> rc2_owned_cage;
  std::unique_ptr<MultiresModifierData,RC2LayerSnapshotRelease> rc2_owned_layers;
  Subdiv *subdiv = nullptr;
  int grid_size = 0;
  int top_level = 0;
  /* Mesh is used to read external displacement. */
  const Mesh *mesh = nullptr;
  /* Identity comparison only. Never dereference a retained modifier pointer
   * to read scalar controls; its evaluated copy can be replaced by CoE. */
  const MultiresModifierData *mmd = nullptr;
  MultiresTextureEvaluation texture;
  float4x4 texture_matrix = float4x4::identity();
  OffsetIndices<int> faces = {};
  const MDisps *mdisps = nullptr;
  const GridPaintMask *masks = nullptr;
  /* Indexed by PTEX face index, contains face/corner which corresponds
   * to it.
   *
   * NOTE: For quad face this is an index of first corner only, since
   * there we only have one PTEX. */
  Array<PolyCornerIndex> ptex_face_corner = {};
  /* Indexed by coarse face index, returns first PTEX face index corresponding
   * to that coarse face. */
  Span<int> face_ptex_offset = {};
  /* Layers that can actually contribute to displacement evaluation.
   * Filtering this list once avoids checking hidden/zero-strength layers for every sample. */
  std::vector<std::unique_ptr<MultiresSculptLayer, HighSampleLayerRelease>> high_sample_layers;
  Vector<const MultiresSculptLayer *> sampled_layers;
  /* Sanity check, is used in debug builds.
   * Controls that initialize() was called prior to eval_displacement(). */
  bool is_initialized = false;
  bool borrowed_native_shadow = false;
  bool staged_binding_complete = false;
  uint64_t reader_generation = 0;
  Vector<MultiresAxisCorrection> axis_shadow;
  float axis_shadow_strength = 0.0f;
};

/* A process-local diagnostic, not part of the production read path.
 * Only active when explicitly enabled from process startup. */
using multires_journal::ReaderCensus;
static ReaderCensus &rc2_reader_census()
{
  static ReaderCensus census;
  return census;
}
std::unique_lock<std::recursive_mutex> displacement_lock_multires_fixture_read()
{
  return multires_journal::rc2_reader_census_enabled() ?
             rc2_reader_census().lock_binding() : ReaderCensus::BindingLock{};
}
ReaderCensus::BatchRead displacement_multires_fixture_batch_read()
{
  if (multires_journal::rc2_reader_census_enabled()) {
    return rc2_reader_census().begin_batch();
  }
  return ReaderCensus::BatchRead{};
}
static void rc2_census_key(ReaderCensus::Dependencies &d,const void *ptr)
{
  if (!ptr) return;
  if (d.keys.size()>=262144) {d.complete=false;return;}
  d.keys.push_back(reinterpret_cast<uintptr_t>(ptr));
}
static void rc2_census_directory(ReaderCensus::Dependencies &d,
                                 const MDisps *directory,
                                 int count)
{
  rc2_census_key(d,directory);
  if (!directory) { if (count) d.complete=false; return; }
  if (count<=0 || count>131072 ||
      MEM_allocN_len(directory)<size_t(count)*sizeof(MDisps)) {
    d.complete=false;
    return;
  }
  for (int i=0;i<count && d.complete;++i) {
    rc2_census_key(d,directory[i].disps);
    rc2_census_key(d,directory[i].hidden);
  }
}
static void rc2_refresh_reader_census(MultiresDisplacementData &data)
{
  if (!multires_journal::rc2_reader_census_enabled()) return;
  try {
    ReaderCensus::Dependencies deps;
    rc2_census_key(deps,data.mesh);
    rc2_census_key(deps,data.mmd);
    rc2_census_key(deps,data.masks);
    /* Native shadow pages have caller-owned storage of unknown allocation
     * type. Do not query MEM extent for that borrowed directory. */
    if (!data.is_initialized || !data.mesh || data.borrowed_native_shadow ||
        CustomData_external_test(const_cast<CustomData *>(&data.mesh->corner_data),CD_MDISPS)) {
      rc2_census_key(deps,data.mdisps);
      deps.complete=false;
    }
    else {
      rc2_census_directory(deps,data.mdisps,data.mesh->corners_num);
    }
    for (const auto *layer:data.sampled_layers) {
      rc2_census_key(deps,layer);
      if (!data.is_initialized) continue;
      rc2_census_key(deps,layer->axis_stage);
      rc2_census_key(deps,layer->residual_stage);
      rc2_census_directory(deps,layer->disps,layer->grids_num);
    }
    if (data.reader_generation) {
      rc2_reader_census().update(data.reader_generation,std::move(deps));
    }
    else {
      data.reader_generation=rc2_reader_census().add(std::move(deps));
    }
  }
  catch (...) {
    rc2_reader_census().mark_incomplete();
  }
}

/* Denotes which grid to use to average value of the displacement read from the
 * grid which corresponds to the PTEX face. */
enum class AverageWith : int8_t {
  None,
  All,
  Prev,
  Next,
};

static int displacement_get_grid_and_coord(const Displacement &displacement,
                                           const int ptex_face_index,
                                           const float u,
                                           const float v,
                                           const MDisps **r_displacement_grid,
                                           float &r_grid_u,
                                           float &r_grid_v)
{
  const MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const IndexRange face = data.faces[face_corner.face_index];
  const int start_grid_index = face.start() + face_corner.corner;
  int corner = 0;
  if (face.size() == 4) {
    float corner_u, corner_v;
    corner = rotate_quad_to_corner(u, v, &corner_u, &corner_v);
    *r_displacement_grid = &data.mdisps[start_grid_index + corner];
    ptex_face_uv_to_grid_uv(corner_u, corner_v, &r_grid_u, &r_grid_v);
  }
  else {
    *r_displacement_grid = &data.mdisps[start_grid_index];
    ptex_face_uv_to_grid_uv(u, v, &r_grid_u, &r_grid_v);
  }
  return corner;
}

static const MDisps *displacement_get_other_grid(const Displacement &displacement,
                                                 const int ptex_face_index,
                                                 const int corner,
                                                 const int corner_delta)
{
  MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const IndexRange face = data.faces[face_corner.face_index];
  const int effective_corner = (face.size() == 4) ? corner : face_corner.corner;
  const int next_corner = (effective_corner + corner_delta + face.size()) % face.size();
  return &data.mdisps[face[next_corner]];
}

BLI_INLINE AverageWith read_displacement_grid(const MultiresDisplacementData &data,
                                              const MDisps &displacement_grid,
                                              const int grid_size,
                                              const float grid_u,
                                              const float grid_v,
                                              float3 &r_tangent_D)
{
  if (displacement_grid.disps == nullptr) {
    r_tangent_D = float3(0.0f);
    return AverageWith::None;
  }
  const int x = roundf(grid_u * (grid_size - 1));
  const int y = roundf(grid_v * (grid_size - 1));
  r_tangent_D = displacement_grid.disps[y * grid_size + x];
  /* Include layers for BOTH the current grid and every neighbour used by seam
   * averaging. Mixing a composed grid with base-only neighbours creates cracks. */
  /* V4.4a big-mesh fast layer sampling.
   *
   * x/y have already been computed once for the base displacement grid above.
   * When a Sculpt Layer grid has the same resolution, read the exact sample
   * directly instead of calling sample_tangent(), which would repeat
   * validation, normalized-coordinate scaling, floor/clamp and interpolation
   * for every layer at every high-resolution sample.
   *
   * Layers stored at a different Multires level keep the established
   * sample_tangent() path, so lower-level editable layers preserve their
   * existing interpolation semantics. */
  if (!data.sampled_layers.is_empty()) {
    const int corner = int(&displacement_grid - data.mdisps);
    const int sample_index = y * grid_size + x;

    for (const MultiresSculptLayer *layer : data.sampled_layers) {
      if (layer->disps != nullptr && corner >= 0 && corner < layer->grids_num) {
        const MDisps &layer_grid = layer->disps[corner];

        if (layer_grid.disps != nullptr &&
            layer_grid.level == displacement_grid.level &&
            layer_grid.totdisp == displacement_grid.totdisp)
        {
          r_tangent_D += float3(layer_grid.disps[sample_index]) * layer->strength;
          continue;
        }
      }

      /* Different-resolution layer: preserve the existing resampling path. */
      float delta[3];
      if (::blender::bke::multires_layers::sample_tangent(
              *layer, corner, grid_size, grid_u, grid_v, delta))
      {
        r_tangent_D += float3(delta);
      }
    }
  }
  if (!data.axis_shadow.is_empty()) {
    const int64_t slot = (&displacement_grid - data.mdisps) * int64_t(grid_size) * grid_size +
                         y * grid_size + x;
    const auto *entry = std::lower_bound(
        data.axis_shadow.begin(),
        data.axis_shadow.end(),
        slot,
        [](const MultiresAxisCorrection &item, int64_t key) { return item.slot < key; });
    if (entry != data.axis_shadow.end() && entry->slot == slot) {
      r_tangent_D.z += entry->tangent_z * data.axis_shadow_strength;
    }
  }
  if (x == 0 && y == 0) {
    return AverageWith::All;
  }
  if (x == 0) {
    return AverageWith::Prev;
  }
  if (y == 0) {
    return AverageWith::Next;
  }
  return AverageWith::None;
}

static void average_convert_grid_coord_to_ptex(const int num_corners,
                                               const int corner,
                                               const float grid_u,
                                               const float grid_v,
                                               float &r_ptex_face_u,
                                               float &r_ptex_face_v)
{
  if (num_corners == 4) {
    rotate_grid_to_quad(corner, grid_u, grid_v, &r_ptex_face_u, &r_ptex_face_v);
  }
  else {
    grid_uv_to_ptex_face_uv(grid_u, grid_v, &r_ptex_face_u, &r_ptex_face_v);
  }
}

static void average_construct_tangent_matrix(Subdiv &subdiv,
                                             const int num_corners,
                                             const int ptex_face_index,
                                             const int corner,
                                             const float u,
                                             const float v,
                                             float3x3 &r_tangent_matrix)
{
  const bool is_quad = num_corners == 4;
  const int quad_corner = is_quad ? corner : 0;
  float3 dummy_P;
  float3 dPdu;
  float3 dPdv;
  eval_limit_point_and_derivatives(&subdiv, ptex_face_index, u, v, dummy_P, dPdu, dPdv);
  BKE_multires_construct_tangent_matrix(r_tangent_matrix, dPdu, dPdv, quad_corner);
}

static void average_read_displacement_tangent(const MultiresDisplacementData &data,
                                              const MDisps &other_displacement_grid,
                                              const float grid_u,
                                              const float grid_v,
                                              float3 &r_tangent_D)
{
  read_displacement_grid(data, other_displacement_grid, data.grid_size, grid_u, grid_v, r_tangent_D);
}

static void average_read_displacement_object(const MultiresDisplacementData &data,
                                             const MDisps &displacement_grid,
                                             const float grid_u,
                                             const float grid_v,
                                             const int ptex_face_index,
                                             const int corner_index,
                                             float3 &r_D)
{
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const int num_corners = data.faces[face_corner.face_index].size();
  /* Get (u, v) coordinate within the other PTEX face which corresponds to
   * the grid coordinates. */
  float u, v;
  average_convert_grid_coord_to_ptex(num_corners, corner_index, grid_u, grid_v, u, v);
  /* Construct tangent matrix which corresponds to partial derivatives
   * calculated for the other PTEX face. */
  float3x3 tangent_matrix;
  average_construct_tangent_matrix(
      *data.subdiv, num_corners, ptex_face_index, corner_index, u, v, tangent_matrix);
  /* Read displacement from other grid in a tangent space. */
  float3 tangent_D;
  average_read_displacement_tangent(data, displacement_grid, grid_u, grid_v, tangent_D);
  /* Convert displacement to object space. */
  r_D = math::transform_direction(tangent_matrix, tangent_D);
}

static void average_get_other_ptex_and_corner(const MultiresDisplacementData &data,
                                              const int ptex_face_index,
                                              const int corner,
                                              const int corner_delta,
                                              int &r_other_ptex_face_index,
                                              int &r_other_corner_index)
{
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const int face_index = face_corner.face_index;
  const int num_corners = data.faces[face_corner.face_index].size();
  const bool is_quad = (num_corners == 4);
  const int start_ptex_face_index = data.face_ptex_offset[face_index];
  r_other_corner_index = (corner + corner_delta + num_corners) % num_corners;
  r_other_ptex_face_index = is_quad ? start_ptex_face_index :
                                      start_ptex_face_index + r_other_corner_index;
}

/* NOTE: Grid coordinates are relative to the other grid already. */
static float3 read_other_displacement(const Displacement &displacement,
                               const int ptex_face_index,
                               const int corner,
                               const float grid_u,
                               const float grid_v,
                               const int corner_delta)
{
  const MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  /* Keep a reference to the grid in the mesh array. read_displacement_grid()
   * uses its address to determine the mesh-corner index when sampling sculpt
   * layers. Copying MDisps here makes that address unrelated to data.mdisps,
   * so layer contributions are skipped (or indexed unpredictably) exactly at
   * the seams where neighboring grids are averaged. */
  const MDisps &other_displacement_grid = *displacement_get_other_grid(
      displacement, ptex_face_index, corner, corner_delta);
  int other_ptex_face_index, other_corner_index;
  average_get_other_ptex_and_corner(
      data, ptex_face_index, corner, corner_delta, other_ptex_face_index, other_corner_index);
  /* Get displacement in object space. */
  float3 other_D;
  average_read_displacement_object(data,
                                   other_displacement_grid,
                                   grid_u,
                                   grid_v,
                                   other_ptex_face_index,
                                   other_corner_index,
                                   other_D);
  return other_D;
}

static void average_with_all(const Displacement &displacement,
                             const int ptex_face_index,
                             const int corner,
                             const float /*grid_u*/,
                             const float /*grid_v*/,
                             float3 &r_D)
{
  const MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const int num_corners = data.faces[face_corner.face_index].size();
  /* Every corner represents the same face-center point. Pairwise averaging
   * gives later corners more weight and makes the result depend on which grid
   * is evaluated first. Sum object-space displacements, then divide once. */
  for (int corner_delta = 1; corner_delta < num_corners; corner_delta++) {
    r_D += read_other_displacement(
        displacement, ptex_face_index, corner, 0.0f, 0.0f, corner_delta);
  }
  r_D /= float(num_corners);
}

static void average_with_next(const Displacement &displacement,
                              const int ptex_face_index,
                              const int corner,
                              const float grid_u,
                              const float /*grid_v*/,
                              float3 &r_D)
{
  r_D = (r_D + read_other_displacement(displacement, ptex_face_index, corner, 0.0f, grid_u, 1)) *
        0.5f;
}

static void average_with_prev(const Displacement &displacement,
                              const int ptex_face_index,
                              const int corner,
                              const float /*grid_u*/,
                              const float grid_v,
                              float3 &r_D)
{
  r_D = (r_D + read_other_displacement(displacement, ptex_face_index, corner, grid_v, 0.0f, -1)) *
        0.5f;
}

static void average_displacement(const Displacement &displacement,
                                 const AverageWith average_with,
                                 const int ptex_face_index,
                                 const int corner,
                                 const float grid_u,
                                 const float grid_v,
                                 float3 &r_D)
{
  switch (average_with) {
    case AverageWith::All:
      average_with_all(displacement, ptex_face_index, corner, grid_u, grid_v, r_D);
      break;
    case AverageWith::Prev:
      average_with_prev(displacement, ptex_face_index, corner, grid_u, grid_v, r_D);
      break;
    case AverageWith::Next:
      average_with_next(displacement, ptex_face_index, corner, grid_u, grid_v, r_D);
      break;
    case AverageWith::None:
      break;
  }
}

static int displacement_get_face_corner(const MultiresDisplacementData &data,
                                        const int ptex_face_index,
                                        const float u,
                                        const float v)
{
  const PolyCornerIndex &face_corner = data.ptex_face_corner[ptex_face_index];
  const int num_corners = data.faces[face_corner.face_index].size();
  const bool is_quad = (num_corners == 4);
  if (is_quad) {
    float dummy_corner_u, dummy_corner_v;
    return rotate_quad_to_corner(u, v, &dummy_corner_u, &dummy_corner_v);
  }

  return face_corner.corner;
}

static void initialize(Displacement *displacement)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement->user_data);
  if (!data.borrowed_native_shadow) {
    multires_ensure_external_read(const_cast<Mesh *>(data.mesh), data.top_level);
    /* External loading may replace the layer storage after attachment.
     * Refresh the borrowed descriptor addresses before any sample read.
     * Native shadow grids belong to the caller and must never be rebound. */
    data.mdisps = static_cast<const MDisps *>(
        CustomData_get_layer(&data.mesh->corner_data, CD_MDISPS));
    data.masks = static_cast<const GridPaintMask *>(
        CustomData_get_layer(&data.mesh->corner_data, CD_GRID_PAINT_MASK));
  }
  data.is_initialized = true;
  rc2_refresh_reader_census(data);
}

/* Shared native mask arithmetic, independent of the sculpt-view mask array.
 * Missing pages represent zero mask; malformed pages never authorize reads. */
static bool texture_mask_influence_r12(const MultiresDisplacementData &data,
                                       const int64_t grid_index,
                                       const float grid_u,
                                       const float grid_v,
                                       float &r_influence)
{
  r_influence = 1.0f;
  if (!data.masks) {
    return true;
  }
  if (!data.mesh || grid_index < 0 || grid_index >= data.mesh->corners_num ||
      MEM_allocN_len(data.masks) < size_t(data.mesh->corners_num) * sizeof(GridPaintMask)) {
    return false;
  }
  const GridPaintMask &mask_grid = data.masks[grid_index];
  if (!mask_grid.data) {
    return true;
  }
  if (mask_grid.level < 1 || mask_grid.level > 13 ||
      !std::isfinite(grid_u) || !std::isfinite(grid_v)) {
    return false;
  }
  const int mask_size = grid_size_from_level(mask_grid.level);
  if (MEM_allocN_len(mask_grid.data) < size_t(mask_size) * mask_size * sizeof(float)) {
    return false;
  }
  const int mx = std::clamp(int(std::round(grid_u * float(mask_size - 1))), 0, mask_size - 1);
  const int my = std::clamp(int(std::round(grid_v * float(mask_size - 1))), 0, mask_size - 1);
  const float value = mask_grid.data[my * mask_size + mx];
  if (!std::isfinite(value)) {
    return false;
  }
  r_influence = 1.0f - std::clamp(value, 0.0f, 1.0f);
  return true;
}

static void eval_displacement(Displacement *displacement,
                              const int ptex_face_index,
                              const float u,
                              const float v,
                              const float3 &dPdu,
                              const float3 &dPdv,
                              float3 &r_D)
{
  MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement->user_data);
  BLI_assert(data.is_initialized);
  const int grid_size = data.grid_size;
  /* Get displacement in tangent space. */
  const MDisps *displacement_grid;
  float grid_u, grid_v;
  const int corner_of_quad = displacement_get_grid_and_coord(
      *displacement, ptex_face_index, u, v, &displacement_grid, grid_u, grid_v);
  /* Read displacement from the current displacement grid and see if any
   * averaging is needed. */
  float3 tangent_D;
  const AverageWith average_with = read_displacement_grid(
      data, *displacement_grid, grid_size, grid_u, grid_v, tangent_D);

  /* Convert it to the object space. */
  float3x3 tangent_matrix;
  BKE_multires_construct_tangent_matrix(tangent_matrix, dPdu, dPdv, corner_of_quad);

  r_D = math::transform_direction(tangent_matrix, tangent_D);
  /* For the boundary points of grid average two (or all) neighbor grids. */
  const int corner = displacement_get_face_corner(data, ptex_face_index, u, v);
  average_displacement(*displacement, average_with, ptex_face_index, corner, grid_u, grid_v, r_D);

  /* Procedural texture displacement is deliberately evaluated after MDisps/layer seam
   * averaging. UV seams are allowed to be discontinuous, so averaging the texture
   * contribution across neighboring grids would smear valid UV discontinuities. */
  if (data.texture.active && data.mesh != nullptr) {
    float tex_delta = multires_texture_displacement_sample(
        data.texture, *data.subdiv, ptex_face_index, u, v, &data.texture_matrix);
    if (tex_delta != 0.0f && data.masks != nullptr && displacement_grid != nullptr) {
      float influence;
      if (!texture_mask_influence_r12(data, displacement_grid - data.mdisps,
                                      grid_u, grid_v, influence)) {
        /* Invalid Mask storage cannot be read. Leave geometry/layers intact. */
        tex_delta = 0.0f;
      }
      else {
        tex_delta *= influence;
      }
    }
    if (tex_delta != 0.0f) {
      r_D += math::transform_direction(tangent_matrix, float3(0.0f, 0.0f, tex_delta));
    }
  }
}

bool displacement_raw_layer_response_stable01(Subdiv &subdiv,
                                              const MDisps *active_directory,
                                              int ptex_face_index,
                                              float u,
                                              float v,
                                              int writer_grid,
                                              int writer_sample,
                                              int axis,
                                              float3 &response,
                                              const bool allow_implicit_interior)
{
  const Displacement *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) ||
      !binding->user_data || !active_directory || axis<0 || axis>2 ||
      !std::isfinite(u) || !std::isfinite(v) || u<0 || u>1 || v<0 || v>1) return false;
  const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (!data.is_initialized || data.subdiv!=&subdiv || data.texture.active ||
      !data.mesh || !data.mdisps || !data.ptex_face_corner.index_range().contains(ptex_face_index) ||
      writer_grid<0 || writer_grid>=data.mesh->corners_num ||
      data.grid_size<2 || data.grid_size>257 || writer_sample<0 ||
      writer_sample>=data.grid_size*data.grid_size) return false;
  const MultiresSculptLayer *active=nullptr;
  for (const MultiresSculptLayer *entry : data.sampled_layers) {
    if (entry->disps==active_directory) {
      if (active) return false;
      active=entry;
    }
  }
  if (!active || active->grids_num!=data.mesh->corners_num ||
      active->level!=data.top_level) return false;
  const auto &pc=data.ptex_face_corner[ptex_face_index];
  if (!data.faces.index_range().contains(pc.face_index)) return false;
  const IndexRange face=data.faces[pc.face_index];
  response=float3(0.0f);
  if (!face.contains(writer_grid)) return true;
  /* Non-quad neighbor PTex/corner mapping requires separate certification. */
  if (face.size()!=4) return false;
  const MDisps *current=nullptr;
  float gu,gv;
  const int corner=displacement_get_grid_and_coord(*binding,ptex_face_index,u,v,&current,gu,gv);
  if (!current || corner<0 || corner>=4) return false;
  if (!current->disps) return true; /* native null-base read does not average */
  const int side=data.grid_size;
  const auto lattice=[&](float x,float y,int &index) {
    if (!std::isfinite(x) || !std::isfinite(y) || x<0 || x>1 || y<0 || y>1) return false;
    const int ix=int(roundf(x*(side-1))),iy=int(roundf(y*(side-1)));
    index=iy*side+ix;
    return index>=0 && index<side*side;
  };
  int index;
  if (!lattice(gu,gv,index)) return false;
  const int x=index%side,y=index/side;
  const int count=(x==0 && y==0)?4:(x==0 || y==0)?2:1;
  const auto add=[&](const MDisps &grid,float grid_u,float grid_v,int ptex,int c,
                     float query_u,float query_v) {
    const int g=int(&grid-data.mdisps);
    int sample;
    if (!lattice(grid_u,grid_v,sample)) return false;
    if (g!=writer_grid || sample!=writer_sample || !grid.disps) return true;
    const MDisps &layer_grid=active_directory[g];
    if (grid.level!=data.top_level || grid.totdisp!=side*side ||
        layer_grid.level!=grid.level || layer_grid.totdisp!=grid.totdisp) return false;
    /* Hypothetical response of a fresh zero page, never an actual reader.
     * Only the exact native interior single-writer lattice is admitted.
     * Shared samples and ordinary callers retain the old refusal. */
    if (!layer_grid.disps &&
        (!allow_implicit_interior || count!=1 || x<=0 || y<=0 ||
         x>=side-1 || y>=side-1 || grid_u!=gu || grid_v!=gv))
      return false;
    float3x3 tangent;
    average_construct_tangent_matrix(subdiv,4,ptex,c,query_u,query_v,tangent);
    const float3 basis=axis==0?tangent.x_axis():axis==1?tangent.y_axis():tangent.z_axis();
    response+=basis*(active->strength/float(count));
    return std::isfinite(response.x) && std::isfinite(response.y) && std::isfinite(response.z);
  };
  if (!add(*current,gu,gv,ptex_face_index,corner,u,v)) return false;
  const auto other=[&](int delta,float other_u,float other_v) {
    const MDisps *grid=displacement_get_other_grid(*binding,ptex_face_index,corner,delta);
    int ptex,c;
    average_get_other_ptex_and_corner(data,ptex_face_index,corner,delta,ptex,c);
    float pu,pv;
    average_convert_grid_coord_to_ptex(4,c,other_u,other_v,pu,pv);
    return grid && add(*grid,other_u,other_v,ptex,c,pu,pv);
  };
  if (count==4) {
    for (int delta=1;delta<4;++delta) if (!other(delta,0,0)) return false;
  }
  else if (x==0) {
    if (!other(-1,gv,0)) return false;
  }
  else if (y==0) {
    if (!other(1,0,gu)) return false;
  }
  return true;
}

bool displacement_raw_read_slots_rc2(const Subdiv &subdiv,
                                     const MDisps *active_directory,
                                     const int ptex_face_index,
                                     const float u,
                                     const float v,
                                     std::array<uint64_t, 4> &slots,
                                     int &count)
{
  count = 0;
  const Displacement *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) ||
      !binding->user_data || !active_directory ||
      !std::isfinite(u) || !std::isfinite(v) || u<0 || u>1 || v<0 || v>1) return false;
  const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (!data.is_initialized || data.subdiv!=&subdiv || data.texture.active ||
      !data.mesh || !data.mdisps || !data.ptex_face_corner.index_range().contains(ptex_face_index) ||
      data.grid_size<2 || data.grid_size>257) return false;
  const MultiresSculptLayer *active=nullptr;
  for (const MultiresSculptLayer *entry : data.sampled_layers) {
    if (entry->disps==active_directory) {
      if (active) return false;
      active=entry;
    }
  }
  if (!active || active->grids_num!=data.mesh->corners_num ||
      active->level!=data.top_level) return false;
  const int side=data.grid_size, area=side*side;
  const auto &pc=data.ptex_face_corner[ptex_face_index];
  if (!data.faces.index_range().contains(pc.face_index)) return false;
  const IndexRange face=data.faces[pc.face_index];
  /* Certify only the native quad mapping, not the general nonquad path. */
  if (face.size()!=4 || face.start()<0 || face.last()>=active->grids_num) return false;
  const MDisps *current=nullptr;
  float gu,gv;
  const int corner=displacement_get_grid_and_coord(*binding,ptex_face_index,u,v,&current,gu,gv);
  if (!current || corner<0 || corner>=4) return false;
  /* Null base returns before the layer loop and disables averaging. */
  if (!current->disps) return true;
  const auto lattice=[&](float x,float y,int &index) {
    if (!std::isfinite(x) || !std::isfinite(y) || x<0 || x>1 || y<0 || y>1) return false;
    const int ix=int(roundf(x*(side-1))),iy=int(roundf(y*(side-1)));
    if (ix<0 || ix>=side || iy<0 || iy>=side) return false;
    index=iy*side+ix;
    return true;
  };
  const auto observe=[&](const MDisps &grid,float x,float y) {
    if (!grid.disps) return true;
    const auto g=&grid-data.mdisps;
    if (g<0 || g>=active->grids_num) return false;
    int sample;
    if (!lattice(x,y,sample) || grid.level!=data.top_level || grid.totdisp!=area) return false;
    const MDisps &layer=active_directory[g];
    if (!layer.disps) return true;
    if (layer.level!=grid.level || layer.totdisp!=grid.totdisp) return false;
    if (count >= int(slots.size())) return false;
    slots[count++] = uint64_t(g) * area + sample;
    return true;
  };
  int index;
  if (!lattice(gu,gv,index) || !observe(*current,gu,gv)) return false;
  const int x=index%side,y=index/side;
  const auto other=[&](int delta,float a,float b) {
    const MDisps *grid=displacement_get_other_grid(*binding,ptex_face_index,corner,delta);
    return grid && observe(*grid,a,b);
  };
  if (x==0 && y==0) {
    for (int delta=1;delta<4;++delta) if (!other(delta,0,0)) return false;
  }
  else if (x==0) {
    if (!other(-1,gv,0)) return false;
  }
  else if (y==0) {
    if (!other(1,0,gu)) return false;
  }
  return true;
}

bool displacement_raw_writer_reads_rc2(const Subdiv &subdiv,
                                       const MDisps *active_directory,
                                       const int ptex_face_index,
                                       const float u,
                                       const float v,
                                       const Span<uint64_t> writers,
                                       uint32_t &writer_mask)
{
  writer_mask = 0;
  std::array<uint64_t, 4> slots{};
  int count;
  if (writers.is_empty() || writers.size() > 4 ||
      !displacement_raw_read_slots_rc2(subdiv, active_directory, ptex_face_index, u, v, slots, count))
  {
    return false;
  }
  const auto &data = *static_cast<const MultiresDisplacementData *>(
      subdiv.displacement_evaluator->user_data);
  const uint64_t extent = uint64_t(data.mesh->corners_num) * data.grid_size * data.grid_size;
  for (int i : writers.index_range()) {
    if (writers[i] >= extent) return false;
  }
  for (int i : writers.index_range()) {
    if (std::find(slots.begin(), slots.begin() + count, writers[i]) != slots.begin() + count) {
      writer_mask |= uint32_t(1) << i;
    }
  }
  return true;
}

void displacement_defer_gpu_retirement(const Subdiv &subdiv)
{
  if (!multires_journal::rc2_reader_census_enabled()) return;
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  const auto *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=
      static_cast<decltype(binding->eval_displacement)>(eval_displacement)) return;
  if (!binding->user_data) {
    rc2_reader_census().mark_incomplete();
    return;
  }
  const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (data.subdiv!=&subdiv || !data.reader_generation) {
    rc2_reader_census().mark_incomplete();
    return;
  }
  rc2_reader_census().defer_retirement(data.reader_generation);
}

static void free_displacement(Displacement *displacement)
{
  MultiresDisplacementData *data = static_cast<MultiresDisplacementData *>(
      displacement->user_data);
  const uint64_t generation=data->reader_generation;
  if (generation) {
    rc2_reader_census().retire(generation, [&]() noexcept { MEM_delete(data); });
  }
  else {
    MEM_delete(data);
  }
  /* Disposable symmetry rebuild campaign: report actual retirement only
   * after the private reader's owned data has been destroyed. Do not
   * dereference its old address or introduce production lifetime authority. */
  static const bool rebuild_probe=[] {
    const char *v=std::getenv("BLENDER_MULTIRES_SYMMETRY_REBUILD_PROBE");
    return v && v[0]=='1' && v[1]=='\0';
  }();
  if (generation && rebuild_probe) {
    try {
      const auto receipt=rc2_reader_census().inspect(generation,{});
      std::printf("[BSE_SYMMETRY_READER_RETIRE] generation=%llu absent=%d complete=%d authority=0\n",
                  static_cast<unsigned long long>(generation),
                  int(receipt.valid && !receipt.self),int(receipt.complete));
      std::fflush(stdout);
    }
    catch (...) {
      rc2_reader_census().mark_incomplete();
    }
  }
}

/* TODO(sergey): This seems to be generally used information, which almost
 * worth adding to a subdiv itself, with possible cache of the value. */
static int count_num_ptex_faces(const Mesh &mesh)
{
  int num_ptex_faces = 0;
  const OffsetIndices faces = mesh.faces();
  for (int face_index = 0; face_index < mesh.faces_num; face_index++) {
    num_ptex_faces += (faces[face_index].size() == 4) ? 1 : faces[face_index].size();
  }
  return num_ptex_faces;
}

static void displacement_data_init_mapping(Displacement &displacement, const Mesh &mesh)
{
  MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  const OffsetIndices faces = mesh.faces();
  const int num_ptex_faces = count_num_ptex_faces(mesh);
  data.ptex_face_corner.reinitialize(num_ptex_faces);
  /* Fill in offsets. */
  int ptex_face_index = 0;
  MutableSpan<PolyCornerIndex> ptex_face_corner = data.ptex_face_corner.as_mutable_span();
  for (int face_index = 0; face_index < mesh.faces_num; face_index++) {
    const IndexRange face = faces[face_index];
    if (face.size() == 4) {
      ptex_face_corner[ptex_face_index].face_index = face_index;
      ptex_face_corner[ptex_face_index].corner = 0;
      ptex_face_index++;
    }
    else {
      for (int corner = 0; corner < face.size(); corner++) {
        ptex_face_corner[ptex_face_index].face_index = face_index;
        ptex_face_corner[ptex_face_index].corner = corner;
        ptex_face_index++;
      }
    }
  }
}

static void displacement_init_data(Displacement &displacement,
                                   Subdiv &subdiv,
                                   const Mesh &mesh,
                                   const MultiresModifierData &mmd)
{
  MultiresDisplacementData &data = *static_cast<MultiresDisplacementData *>(
      displacement.user_data);
  data.subdiv = &subdiv;
  data.grid_size = grid_size_from_level(mmd.totlvl);
  data.top_level = mmd.totlvl;
  data.mesh = &mesh;
  data.mmd = &mmd;
  data.texture = multires_texture_evaluation(mesh, mmd);
  data.faces = mesh.faces();
  data.mdisps = static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  data.masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  data.face_ptex_offset = face_ptex_offset_get(&subdiv);
  data.sampled_layers.clear();
  data.sampled_layers.reserve(mmd.sculpt_layers.count());
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) == 0 || !std::isfinite(layer.strength) ||
        std::abs(layer.strength) < 1e-6f || layer.disps == nullptr || layer.level <= 0)
    {
      continue;
    }
    data.sampled_layers.append(&layer);
  }
  data.is_initialized = false;
  displacement_data_init_mapping(displacement, mesh);
}

/* H08: private retained views only. No adoption of a live or evaluated legacy master.
 * Stage every descriptor before replacing the borrowed list. The base mesh/CCG
 * still follows its existing lifetime contract. Caller must serialize the source. */
static void displacement_try_high_sample_snapshot(MultiresDisplacementData &data,
                                                  const Mesh &mesh,
                                                  const MultiresModifierData &mmd)
try
{
  const char *enabled = std::getenv("BLENDER_MULTIRES_HIGH_READ_SNAPSHOT_H08");
  if (!enabled || std::strcmp(enabled, "1") != 0 ||
      std::strcmp(mmd.modifier.name, "RC2_Q09_CORRECTED_FIXTURE") == 0 ||
      multires_layers::correction_stage_present(mmd) || data.texture.active ||
      mmd.sculpt_shrinkwrap_enabled || data.sampled_layers.is_empty() ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS)) {
    return;
  }
  decltype(data.high_sample_layers) staged;
  staged.reserve(data.sampled_layers.size());
  for (const MultiresSculptLayer *source : data.sampled_layers) {
    if (source->grids_num != mesh.corners_num || source->level != mmd.totlvl) return;
    std::unique_ptr<MultiresSculptLayer, HighSampleLayerRelease> reader(
        multires_layers::clone_detached_high_reader(*source));
    if (!reader) return;
    staged.push_back(std::move(reader));
  }
  data.high_sample_layers = std::move(staged);
  for (int i = 0; i < data.sampled_layers.size(); ++i) {
    data.sampled_layers[i] = data.high_sample_layers[size_t(i)].get();
  }
}
catch (const std::bad_alloc &) {
  /* No borrowed pointer was replaced. */
}
catch (const std::length_error &) {
  /* No borrowed pointer was replaced. */
}

static void displacement_init_functions(Displacement *displacement)
{
  displacement->initialize = initialize;
  displacement->eval_displacement = eval_displacement;
  displacement->free = free_displacement;
}

/* PERF06-F16: one detached construction path for the three Multires
 * binding users. Neither raw allocation escapes if mapping or layer-list
 * preparation throws. The caller publishes only a completed binding. */
static Displacement *displacement_build_multires_binding(
    Subdiv &subdiv,
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    const float4x4 &texture_matrix)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  const auto destroy_binding = [](Displacement *value) { MEM_delete(value); };
  const auto destroy_data = [](MultiresDisplacementData *value) { MEM_delete(value); };
  std::unique_ptr<Displacement, decltype(destroy_binding)> binding(
      MEM_new_zeroed<Displacement>("multires displacement"), destroy_binding);
  std::unique_ptr<MultiresDisplacementData, decltype(destroy_data)> data(
      MEM_new<MultiresDisplacementData>("multires displacement data"), destroy_data);
  binding->user_data = data.get();
  displacement_init_data(*binding, subdiv, mesh, mmd);
  displacement_try_high_sample_snapshot(*data, mesh, mmd);
  data->texture_matrix = texture_matrix;
  displacement_init_functions(binding.get());
  rc2_refresh_reader_census(*data);
  data.release();
  return binding.release();
}

void displacement_attach_from_multires(Subdiv *subdiv,
                                       const Mesh *mesh,
                                       const MultiresModifierData *mmd,
                                       const float4x4 &texture_matrix)
{
  /* Retire the prior binding before taking the preparation lock.
   * A caller already holding the recursive boundary still owns its
   * outer reservation. The new descriptor is read and installed under
   * one lock, after the old slot has been unpublished. */
  displacement_detach(subdiv);
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  /* It is possible to have mesh without CD_MDISPS layer. Happens when using
   * dynamic topology. */
  if (!CustomData_has_layer(&mesh->corner_data, CD_MDISPS)) {
    return;
  }
  /* Finish only after the detached binding is completely prepared. */
  subdiv->displacement_evaluator = displacement_build_multires_binding(
      *subdiv, *mesh, *mmd, texture_matrix);
}

bool displacement_attach_owned_corrected_rc2(Subdiv &subdiv,
                                              const Mesh &mesh,
                                              const MultiresModifierData &mmd,
                                              const Subdiv *previous)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  /* Deliberately bounded diagnostic owner. A CCG outlives the evaluated
   * modifier's CoE payloads; a registry of opaque addresses cannot keep
   * these allocations alive. Do not silently use this copy for production. */
  const char *enabled=std::getenv("BSE_RC2_CORRECTED_EVAL");
  if (!enabled || std::strcmp(enabled,"1")!=0 ||
      std::strcmp(mmd.modifier.name,"RC2_Q09_CORRECTED_FIXTURE")!=0 ||
      mmd.totlvl<2 || mmd.totlvl>9 ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      mmd.sculpt_layers.count()>16 || mesh.corners_num<=0 ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data),CD_MDISPS))
    return false;
  const int side=grid_size_from_level(mmd.totlvl);
  if (int64_t(mesh.corners_num)*side*side>131072) return false;
  try {
    const auto inventory=multires_layers::inspect_storage(mmd,mesh,true);
    if (inventory.rejected || inventory.binding!=multires_owner::Binding::Matched)
      return false;
    constexpr uint64_t limit=32ULL*1024*1024;
    uint64_t logical_bytes=0;
    for (const uint64_t n:inventory.bytes) {
      if (n>limit-logical_bytes) return false;
      logical_bytes+=n;
    }
    for (const auto &layer:mmd.sculpt_layers) {
      if (layer.base_deltas || layer.base_verts_num ||
          !multires_layers::axis_stage_valid(layer) ||
          !multires_layers::residual_stage_valid(layer)) return false;
      const uint64_t n=uint64_t(layer.axis_stage_num)*sizeof(MultiresLayerAxisStage)+
                       uint64_t(layer.residual_stage_num)*sizeof(MultiresLayerResidualStage);
      if (n>limit-logical_bytes) return false;
      logical_bytes+=n;
    }
    const double cage_start=BLI_time_now_seconds();
    std::unique_ptr<Mesh,RC2CageRelease> cage(BKE_mesh_copy_for_eval(mesh));
    const double cage_ms=(BLI_time_now_seconds()-cage_start)*1000.0;
    const double layer_start=BLI_time_now_seconds();
    std::unique_ptr<MultiresModifierData,RC2LayerSnapshotRelease> layers(
        MEM_new<MultiresModifierData>("RC2 private evaluator layer owner"));
    if (!cage || !layers) return false;
    /* Start from an empty DNA object: never shallow-copy owning slots.
     * The binding consumes only exact level, corner IDs, stack payloads
     * and disabled procedural controls. Copy uses the established native
     * layer/companion duplication and cleanup routines. */
    layers->totlvl=mmd.totlvl;
    layers->sculptlvl=mmd.sculptlvl;
    layers->modifier.persistent_uid=mmd.modifier.persistent_uid;
    const char *shared_env=std::getenv("BSE_RC2_SHARED_HIGH");
    const char *live_env=std::getenv("BSE_RC2_LIVE_PUBLISH");
    const bool shared=shared_env && std::strcmp(shared_env,"1")==0 &&
                      live_env && std::strcmp(live_env,"1")==0;
    /* Lean reader still owns a separate cage. Its texture/shrinkwrap
     * gates above ensure no procedural color/Face Set dependence. Only
     * the displacement descriptor is projected, not the native master. */
    const char *lean_env=std::getenv("BSE_RC2_LEAN_READER");
    const bool lean=shared && lean_env && std::strcmp(lean_env,"1")==0;
    auto expected_inventory=inventory;
    if (lean) {
      using multires_changes::Channel;
      for (const auto channel:{Channel::Colors,Channel::FaceSets}) {
        const size_t i=size_t(channel);
        expected_inventory.bytes[i]=0;
        expected_inventory.descriptors[i]=0;
        expected_inventory.materialized[i]=0;
      }
    }
    if (shared) {
      std::printf("[STABLE01_RC2_HIGH_BEGIN] prior=%d layers=%d corners=%d authority=0\n",
                  int(previous!=nullptr),int(mmd.sculpt_layers.count()),mesh.corners_num);
      std::fflush(stdout);
      const RC2LayerSnapshotRelease *prior=nullptr;
      if (previous) {
        const auto *binding=previous->displacement_evaluator;
        if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data)
          return rc2_high_refuse("attach","prior_binding");
        const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
        if (data.subdiv!=previous || !data.is_initialized || !data.staged_binding_complete ||
            !data.rc2_owned_layers || !data.rc2_owned_cage ||
            data.mmd!=data.rc2_owned_layers.get() || data.mesh!=data.rc2_owned_cage.get())
          return rc2_high_refuse("attach","prior_owner");
        prior=&data.rc2_owned_layers.get_deleter();
        if (!prior->leased) return rc2_high_refuse("attach","prior_not_leased");
      }
      auto &owner=layers.get_deleter();
      if (!rc2_prepare_high_leases(mmd,prior,owner,lean)) return false;
      if (lean) {
        using multires_changes::Channel;
        owner.stats.omitted_companion_bytes=inventory.bytes[size_t(Channel::Colors)]+
                                            inventory.bytes[size_t(Channel::FaceSets)];
      }
      multires_layers::copy_rc2_private_without_high(*layers,mmd,lean);
      if (!rc2_install_high_leases(*layers,mmd,owner)) return false;
      std::printf("[STABLE01_RC2_HIGH_INSTALLED] copied=%llu shared=%llu authority=0\n",
                  static_cast<unsigned long long>(owner.stats.copied_pages),
                  static_cast<unsigned long long>(owner.stats.shared_pages));
      if (owner.stats.interned_pages || (std::getenv("BSE_RC2_HIGH_INTERN") &&
          std::strcmp(std::getenv("BSE_RC2_HIGH_INTERN"), "1") == 0)) {
        std::printf("[HIGH_COW01_PRIVATE_INTERN] pages=%llu bytes=%llu newly_copied_bytes=%llu authority=0\n",
                    static_cast<unsigned long long>(owner.stats.interned_pages),
                    static_cast<unsigned long long>(owner.stats.interned_bytes),
                    static_cast<unsigned long long>(owner.stats.copied_bytes));
      }
      std::fflush(stdout);
    }
    else {
      multires_layers::copy(*layers,mmd);
    }
    const double layer_ms=(BLI_time_now_seconds()-layer_start)*1000.0;
    const double verify_start=BLI_time_now_seconds();
    const auto copied=multires_layers::inspect_storage(*layers,*cage,true);
    if (copied.rejected || copied.binding!=expected_inventory.binding ||
        copied.bytes!=expected_inventory.bytes || copied.descriptors!=expected_inventory.descriptors ||
        copied.materialized!=expected_inventory.materialized)
      return shared?rc2_high_refuse("attach","inventory"):false;
    const double inventory_ms=(BLI_time_now_seconds()-verify_start)*1000.0;
    const double bind_start=BLI_time_now_seconds();
    displacement_attach_from_multires(&subdiv,cage.get(),layers.get(),float4x4::identity());
    if (!subdiv.displacement_evaluator)
      return shared?rc2_high_refuse("attach","displacement"):false;
    auto &data=*static_cast<MultiresDisplacementData *>(subdiv.displacement_evaluator->user_data);
    /* Transfer BEFORE binding the correction ranges. A later refusal
     * leaves the caller's Subdiv as the sole owner until destruction. */
    data.rc2_owned_cage=std::move(cage);
    data.rc2_owned_layers=std::move(layers);
    if (!displacement_bind_staged_corrections(
            subdiv,*data.rc2_owned_cage,*data.rc2_owned_layers))
      return shared?rc2_high_refuse("attach","correction_binding"):false;
    const double bind_ms=(BLI_time_now_seconds()-bind_start)*1000.0;
    std::printf("[STABLE01_RC2_OWNED_COST] prior=%d cage_ms=%.6f layer_ms=%.6f "
                "inventory_ms=%.6f bind_ms=%.6f cage_shared=0 authority=0\n",
                int(previous!=nullptr),cage_ms,layer_ms,inventory_ms,bind_ms);
    std::printf("[STABLE01_RC2_OWNED_EVALUATOR] result=BOUND logical_bytes=%llu "
                "cage_owned=1 layers_owned=1 authority=0\n",
                static_cast<unsigned long long>(logical_bytes));
    std::fflush(stdout);
    return true;
  }
  catch (...) { return false; }
}

bool displacement_owned_high_stats_rc2(const Subdiv &subdiv,MultiresOwnedHighStatsRC2 &result)
{
  result={};
  const auto *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data)
    return false;
  const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (data.subdiv!=&subdiv || !data.is_initialized || !data.staged_binding_complete ||
      !data.rc2_owned_layers || data.mmd!=data.rc2_owned_layers.get()) return false;
  const auto &owner=data.rc2_owned_layers.get_deleter();
  if (!owner.leased) return false;
  uint64_t count=0;
  for (const auto &page:owner.pages) {
    if (!page.owner.data() || !page.slot || page.slot->disps!=page.owner.data() ||
        page.slot->totdisp!=page.samples || page.slot->level!=page.level ||
        page.owner.size()!=page.samples) return false;
    ++count;
  }
  if (count!=owner.stats.copied_pages+owner.stats.shared_pages ||
      owner.stats.legacy_shared_pages>owner.stats.shared_pages ||
      owner.stats.legacy_shared_bytes>owner.stats.shared_bytes) return false;
  uint64_t legacy_pages=0,legacy_bytes=0,interned_pages=0,interned_bytes=0;
  for (const auto &page:owner.pages) {
    const uint64_t bytes=uint64_t(page.samples)*sizeof(float[3]);
    if (page.interned) {
      if (!page.shared) return false;
      ++interned_pages;
      interned_bytes+=bytes;
    }
    else if (page.uid==0 && page.shared) {
      ++legacy_pages;
      legacy_bytes+=bytes;
    }
  }
  if (legacy_pages!=owner.stats.legacy_shared_pages ||
      legacy_bytes!=owner.stats.legacy_shared_bytes ||
      interned_pages!=owner.stats.interned_pages ||
      interned_bytes!=owner.stats.interned_bytes ||
      legacy_pages+interned_pages>owner.stats.shared_pages ||
      legacy_bytes+interned_bytes>owner.stats.shared_bytes) return false;
  result=owner.stats;
  return true;
}

/* D4D9C1-C2: exchange a complete corrected owned binding. The native
 * descriptor and its numeric evaluator stay at their original addresses.
 * Rebase the two descriptor back-pointers and PTEX spans before either
 * binding is used again. The Low index must travel with its owned pages.
 * No general-purpose rebind of borrowed DNA or concurrent evaluator. */
bool displacement_swap_owned_corrected_rc2(Subdiv &a, Subdiv &b)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  const char *enabled=std::getenv("BSE_RC2_LIVE_PUBLISH");
  if (!enabled || std::strcmp(enabled,"1")!=0 || &a==&b ||
      !a.evaluator || !b.evaluator || a.evaluator==b.evaluator ||
      !settings_equal(&a.settings,&b.settings) ||
      !a.displacement_evaluator || !b.displacement_evaluator ||
      a.displacement_evaluator==b.displacement_evaluator)
    return false;
  const auto admitted=[](const Subdiv &s) {
    return s.rc2_force_scalar && s.rc2_bound_residual_area>0 &&
           s.rc2_raw_position_shadow.is_empty() && s.rc2_tangent_low_shadow.is_empty() &&
           !s.rc2_tangent_low_directory && !s.rc2_tangent_low_area &&
           !s.shape_key_spare_evaluator &&
           s.displacement_evaluator->eval_displacement==static_cast<decltype(s.displacement_evaluator->eval_displacement)>(eval_displacement) &&
           s.displacement_evaluator->user_data;
  };
  if (!admitted(a) || !admitted(b) ||
      a.rc2_bound_residual_area!=b.rc2_bound_residual_area) return false;
  auto &x=*static_cast<MultiresDisplacementData *>(a.displacement_evaluator->user_data);
  auto &y=*static_cast<MultiresDisplacementData *>(b.displacement_evaluator->user_data);
  const auto owned=[](const Subdiv &s,const MultiresDisplacementData &v) {
    return v.subdiv==&s && v.is_initialized && v.staged_binding_complete &&
           v.reader_generation && !v.borrowed_native_shadow && !v.texture.active &&
           v.rc2_owned_cage && v.rc2_owned_layers && v.mesh==v.rc2_owned_cage.get() &&
           v.mmd==v.rc2_owned_layers.get() && v.mdisps &&
           v.face_ptex_offset.data()==s.cache_.face_ptex_offset.data() &&
           v.face_ptex_offset.size()==s.cache_.face_ptex_offset.size();
  };
  if (!owned(a,x) || !owned(b,y) || x.reader_generation==y.reader_generation ||
      x.mesh==y.mesh || x.mmd==y.mmd || x.top_level!=y.top_level ||
      x.grid_size!=y.grid_size || x.mmd->modifier.persistent_uid!=y.mmd->modifier.persistent_uid ||
      x.mmd->sculpt_layers.count()!=y.mmd->sculpt_layers.count()) return false;
  const auto exact=[](const auto &u,const auto &v) {
    return u.size()==v.size() && (u.is_empty() ||
           std::memcmp(u.data(),v.data(),u.size_in_bytes())==0);
  };
  if (!exact(x.mesh->vert_positions(),y.mesh->vert_positions()) ||
      !exact(x.mesh->edges(),y.mesh->edges()) ||
      !exact(x.mesh->corner_verts(),y.mesh->corner_verts()) ||
      !exact(x.mesh->corner_edges(),y.mesh->corner_edges()) ||
      !exact(x.mesh->faces().data(),y.mesh->faces().data()) ||
      !exact(x.face_ptex_offset,y.face_ptex_offset) ||
      !topology_matches_mesh(a,a.settings,*y.mesh) ||
      !topology_matches_mesh(b,b.settings,*x.mesh)) return false;
  /* All potentially allocating topology/converter checks precede stores.
   * Array moves transfer their owning storage; the bindings are private. */
  std::swap(a.displacement_evaluator,b.displacement_evaluator);
  std::swap(a.rc2_bound_residuals,b.rc2_bound_residuals);
  std::swap(a.rc2_bound_residual_ranges,b.rc2_bound_residual_ranges);
  std::swap(a.rc2_bound_residual_area,b.rc2_bound_residual_area);
  std::swap(a.rc2_force_scalar,b.rc2_force_scalar);
  x.subdiv=&b;
  y.subdiv=&a;
  x.face_ptex_offset=b.cache_.face_ptex_offset.as_span();
  y.face_ptex_offset=a.cache_.face_ptex_offset.as_span();
  return true;
}

bool displacement_set_multires_axis_shadow(Subdiv &subdiv,
                                            const MultiresSculptLayer &layer,
                                            const Span<MultiresAxisCorrection> corrections)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  Displacement *binding = subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement != static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data) {
    return false;
  }
  auto &data = *static_cast<MultiresDisplacementData *>(binding->user_data);
  if (data.is_initialized || !data.axis_shadow.is_empty() || !data.mdisps ||
      corrections.is_empty() || corrections.size() > 128 ||
      !data.sampled_layers.contains(&layer) || layer.level != data.top_level)
  {
    return false;
  }
  const int side = data.grid_size;
  const int area = side * side;
  int64_t previous = -1;
  for (const MultiresAxisCorrection &item : corrections) {
    if (item.slot <= previous || item.slot >= int64_t(data.mesh->corners_num) * area ||
        !std::isfinite(item.tangent_z) || item.tangent_z == 0.0f)
    {
      return false;
    }
    const int grid = int(item.slot / area);
    const int sample = int(item.slot % area);
    if (sample % side == 0 || sample % side == side - 1 ||
        sample / side == 0 || sample / side == side - 1 || grid >= layer.grids_num)
    {
      return false;
    }
    const MDisps &base = data.mdisps[grid];
    const MDisps &active = layer.disps[grid];
    if (!base.disps || !active.disps || base.level != data.top_level ||
        active.level != base.level || base.totdisp != area || active.totdisp != area)
    {
      return false;
    }
    previous = item.slot;
  }
  data.axis_shadow.extend(corrections);
  data.axis_shadow_strength = layer.strength;
  subdiv.rc2_force_scalar = true;
  return true;
}

/* Q09A: one explicit persistent-record binder shared by the private
 * numerical oracle and the admitted modifier CCG path. All checks precede
 * activation of copied Axis and indexed Low. Failure leaves the caller
 * responsible for discarding this fresh, uninitialized displacement binding.
 * The only supported consumer is exact-level scalar CCG evaluation. */
bool displacement_bind_staged_corrections(Subdiv &subdiv,
                                          const Mesh &mesh,
                                          const MultiresModifierData &mmd,
                                          const bool explicit_axis)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  if (!subdiv.displacement_evaluator || mmd.totlvl < 2 || mmd.totlvl > 9 ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS) ||
      !subdiv.rc2_bound_residuals.is_empty() || !subdiv.rc2_bound_residual_ranges.is_empty() ||
      !subdiv.rc2_tangent_low_shadow.is_empty() || !subdiv.rc2_raw_position_shadow.is_empty())
    return false;
  const auto *binding = subdiv.displacement_evaluator;
  if (binding->eval_displacement != static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data) return false;
  const auto &data = *static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (data.is_initialized || data.subdiv != &subdiv || data.mesh != &mesh ||
      data.mmd != &mmd || data.borrowed_native_shadow || data.texture.active ||
      !data.high_sample_layers.empty() ||
      !data.axis_shadow.is_empty() || subdiv.rc2_force_scalar) return false;
  const int side = grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  if (mesh.corners_num <= 0 || int64_t(mesh.corners_num) * area > 1048576) return false;
  const auto grid_to_face = mesh.corner_to_face_map();
  for (const auto &entry : mmd.sculpt_layers) {
    if (entry.base_deltas || entry.base_verts_num) return false;
  }
  Vector<MultiresAxisCorrection> typed_axis;
  const MultiresSculptLayer *typed_owner = nullptr;
  for (const auto &entry : mmd.sculpt_layers) {
    if (!multires_layers::axis_stage_present(entry)) continue;
    if (typed_owner || explicit_axis ||
        !multires_layers::axis_stage_valid(entry) ||
        entry.level != mmd.totlvl || entry.grids_num != mesh.corners_num || !entry.disps ||
        !std::isfinite(entry.strength) ||
        MEM_allocN_len(entry.disps) < size_t(entry.grids_num) * sizeof(MDisps) ||
        !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != mesh.corners_num ||
        MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int) ||
        grid_to_face.size() != mesh.corners_num) return false;
    typed_owner = &entry;
    std::unordered_map<int, int> by_corner;
    for (int g = 0; g < mesh.corners_num; ++g) {
      const int id = mmd.sculpt_corner_ids[g];
      if (id <= 0 || !by_corner.emplace(id, g).second) return false;
    }
    const auto *base = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
    if (!base || MEM_allocN_len(base) < size_t(mesh.corners_num) * sizeof(MDisps)) return false;
    const auto faces = mesh.faces();
    for (int j = 0; j < entry.axis_stage_num; ++j) {
      const auto &record = entry.axis_stage[j];
      const auto it = by_corner.find(record.corner_id);
      if (it == by_corner.end()) return false;
      const int g = it->second, f = grid_to_face[g];
      if (!faces.index_range().contains(f) || faces[f].size() != 4 ||
          !faces[f].contains(g)) return false;
      const auto &grid = entry.disps[g], &native = base[g];
      if (!grid.disps || !native.disps || grid.level != mmd.totlvl ||
          native.level != mmd.totlvl || grid.totdisp != area ||
          native.totdisp != area ||
          MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]) ||
          MEM_allocN_len(native.disps) < size_t(area) * sizeof(float[3]) ||
          std::memcmp(grid.disps[record.sample], record.high, sizeof(record.high)) != 0)
        return false;
      typed_axis.append({int64_t(g) * area + record.sample, record.tangent_z});
    }
    std::sort(typed_axis.begin(), typed_axis.end(),
              [](const auto &a, const auto &b) { return a.slot < b.slot; });
    if (!multires_layers::is_effective(entry)) typed_axis.clear();
  }
  if (!mmd.sculpt_corner_ids ||
      mmd.sculpt_corner_ids_num != mesh.corners_num ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int)) return false;
  const auto inventory = multires_layers::inspect_storage(mmd, mesh, true);
  if (inventory.binding != multires_owner::Binding::Matched || inventory.rejected) return false;
  const auto faces = mesh.faces();
  const auto offsets = face_ptex_offset_get(&subdiv);
  if (offsets.size() != faces.size() + 1 || grid_to_face.size() != mesh.corners_num)
    return false;
  std::unordered_map<int, int> corner_grid;
  for (int g = 0; g < mesh.corners_num; ++g) {
    const int id = mmd.sculpt_corner_ids[g];
    if (id <= 0 || !corner_grid.emplace(id, g).second) return false;
  }
  std::vector<int> uids;
  for (const auto &layer : mmd.sculpt_layers) uids.push_back(layer.sculpt_uid);
  if (!multires_layer_residual::inspect_ids(
           std::move(uids), mmd.sculpt_layer_uid_high_water).valid) return false;
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!base || MEM_allocN_len(base) < size_t(mesh.corners_num) * sizeof(MDisps)) return false;
  std::vector<MultiresBoundResidual> records;
  size_t total = 0;
  int ordinal = 0;
  for (const auto &layer : mmd.sculpt_layers) {
    const int current = ordinal++;
    if (!multires_layers::residual_stage_present(layer)) continue;
    if (!multires_layers::residual_stage_valid(layer) ||
        layer.sculpt_uid <= 0 || layer.level != mmd.totlvl || !layer.disps ||
        layer.grids_num != mesh.corners_num ||
        MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps) ||
        !std::isfinite(layer.strength)) return false;
    total += size_t(layer.residual_stage_num);
    if (total > 512) return false;
    for (int j = 0; j < layer.residual_stage_num; ++j) {
      const auto &r = layer.residual_stage[j];
      const auto found = corner_grid.find(r.corner_id);
      if (found == corner_grid.end()) return false;
      const int g = found->second, f = grid_to_face[g];
      if (!faces.index_range().contains(f) || faces[f].size() != 4 ||
          !faces[f].contains(g) || offsets[f + 1] != offsets[f] + 1) return false;
      const auto &grid = layer.disps[g];
      const auto &native = base[g];
      if (!grid.disps || !native.disps || grid.level != mmd.totlvl ||
          native.level != mmd.totlvl || grid.totdisp != area ||
          native.totdisp != area ||
          MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]) ||
          MEM_allocN_len(native.disps) < size_t(area) * sizeof(float[3]) ||
          std::memcmp(grid.disps[r.sample], r.high, sizeof(r.high)) != 0) return false;
      if (multires_layers::is_effective(layer)) {
        records.push_back({offsets[f], current, layer.disps,
                           uint64_t(g) * area + uint64_t(r.sample), float3(r.low)});
      }
    }
  }
  std::sort(records.begin(), records.end(), [](const auto &a, const auto &b) {
    if (a.ptex != b.ptex) return a.ptex < b.ptex;
    if (a.ordinal != b.ordinal) return a.ordinal < b.ordinal;
    return a.slot < b.slot;
  });
  for (size_t j = 1; j < records.size(); ++j) {
    if (records[j-1].ptex == records[j].ptex && records[j-1].ordinal == records[j].ordinal &&
        records[j-1].slot == records[j].slot) return false;
  }
  /* Validate and install Axis before publishing Low residual storage. A rejected
   * Axis binding must not leave the private evaluator with active Low terms.
   * The caller still discards this fresh binding on any failure. */
  if (!typed_axis.is_empty() &&
      !displacement_set_multires_axis_shadow(subdiv, *typed_owner, typed_axis.as_span()))
    return false;
  subdiv.rc2_bound_residuals.reinitialize(records.size());
  std::copy(records.begin(), records.end(), subdiv.rc2_bound_residuals.begin());
  /* Precompute the contiguous face/layer spans. The bounded record count
   * is already <=512, so indices fit int. No allocation proportional to
   * the number of subdivided samples or all coarse faces. */
  Vector<MultiresBoundResidualRange> ranges;
  for (int first = 0; first < int(records.size());) {
    int last = first + 1;
    while (last < int(records.size()) && records[last].ptex == records[first].ptex &&
           records[last].ordinal == records[first].ordinal) ++last;
    ranges.append({records[first].ptex, first, last});
    first = last;
  }
  subdiv.rc2_bound_residual_ranges.reinitialize(ranges.size());
  std::copy(ranges.begin(), ranges.end(), subdiv.rc2_bound_residual_ranges.begin());
  subdiv.rc2_bound_residual_area = area;
  subdiv.rc2_force_scalar = true;

  /* Set only after the entire typed binding completed. Explicit shadow
   * substitutions are intentionally not eligible for descriptor retarget. */
  static_cast<MultiresDisplacementData *>(binding->user_data)->staged_binding_complete =
      !explicit_axis;
  return true;
}

/* RC2 D4D4b: rebase every borrowed descriptor identity in an otherwise
 * identical, exclusively owned prepared evaluator. The source and target
 * descriptors must both remain valid through this call. This is NOT a
 * means of updating a concurrently used evaluator. */
bool displacement_retarget_staged_corrections(Subdiv &subdiv,
                                               const Mesh &mesh,
                                               const MultiresModifierData &source,
                                               const MultiresModifierData &target)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  const auto *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data ||
      &source==&target || !subdiv.rc2_force_scalar ||
      !subdiv.rc2_raw_position_shadow.is_empty() || !subdiv.rc2_tangent_low_shadow.is_empty() ||
      subdiv.rc2_tangent_low_directory || subdiv.rc2_tangent_low_area ||
      source.sculpt_displacement_enabled || target.sculpt_displacement_enabled ||
      source.sculpt_shrinkwrap_enabled || target.sculpt_shrinkwrap_enabled ||
      source.modifier.persistent_uid!=target.modifier.persistent_uid ||
      source.totlvl!=target.totlvl || source.sculptlvl!=target.sculptlvl ||
      source.totlvl<2 || source.totlvl>9 ||
      source.sculpt_layers.count()!=target.sculpt_layers.count() ||
      source.sculpt_layers.count()>16 || mesh.corners_num<=0 ||
      !source.sculpt_corner_ids || !target.sculpt_corner_ids ||
      source.sculpt_corner_ids_num!=mesh.corners_num ||
      target.sculpt_corner_ids_num!=mesh.corners_num ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data),CD_MDISPS))
    return false;
  auto &data=*static_cast<MultiresDisplacementData *>(binding->user_data);
  if (!data.is_initialized || !data.staged_binding_complete ||
      data.borrowed_native_shadow || data.texture.active ||
      data.subdiv!=&subdiv || data.mesh!=&mesh || data.mmd!=&source ||
      data.rc2_owned_cage || data.rc2_owned_layers || !data.high_sample_layers.empty() ||
      data.top_level!=source.totlvl ||
      data.grid_size!=grid_size_from_level(source.totlvl) ||
      !data.mdisps ||
      data.mdisps!=CustomData_get_layer(&mesh.corner_data,CD_MDISPS) ||
      data.masks!=CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK) ||
      data.faces.data().data()!=mesh.faces().data().data() ||
      data.faces.size()!=mesh.faces_num)
    return false;
  const int area=data.grid_size*data.grid_size;
  if (int64_t(mesh.corners_num)*area>131072 ||
      subdiv.rc2_bound_residual_area!=area) return false;
  const size_t corner_bytes=size_t(mesh.corners_num)*sizeof(int);
  if (MEM_allocN_len(source.sculpt_corner_ids)<corner_bytes ||
      MEM_allocN_len(target.sculpt_corner_ids)<corner_bytes ||
      std::memcmp(source.sculpt_corner_ids,target.sculpt_corner_ids,corner_bytes)!=0)
    return false;
  Settings before{},after{};
  BKE_multires_subdiv_settings_init(&before,&source);
  BKE_multires_subdiv_settings_init(&after,&target);
  if (!settings_equal(&before,&after) || !settings_equal(&before,&subdiv.settings))
    return false;
  const auto a_inventory=multires_layers::inspect_storage(source,mesh,true);
  const auto b_inventory=multires_layers::inspect_storage(target,mesh,true);
  if (a_inventory.binding!=multires_owner::Binding::Matched || a_inventory.rejected ||
      b_inventory.binding!=multires_owner::Binding::Matched || b_inventory.rejected)
    return false;

  /* Prepare a mapping for every ordinal, not merely the active layer:
   * Low records refer to stack ordinals and directory identities. No
   * allocation or callback is allowed during the final pointer exchange. */
  std::vector<const MultiresSculptLayer *> old_layers,new_layers,next_sampled;
  for (const auto &layer:source.sculpt_layers) old_layers.push_back(&layer);
  for (const auto &layer:target.sculpt_layers) new_layers.push_back(&layer);
  for (size_t i=0;i<old_layers.size();++i) {
    const auto &a=*old_layers[i],&b=*new_layers[i];
    if (a.sculpt_uid!=b.sculpt_uid || a.level!=b.level || a.flag!=b.flag ||
        std::memcmp(&a.strength,&b.strength,sizeof(float))!=0 ||
        a.base_deltas || b.base_deltas || a.base_verts_num || b.base_verts_num ||
        a.grids_num!=b.grids_num || bool(a.disps)!=bool(b.disps) ||
        !multires_layers::axis_stage_valid(a) || !multires_layers::axis_stage_valid(b) ||
        !multires_layers::residual_stage_valid(a) || !multires_layers::residual_stage_valid(b) ||
        a.axis_stage_num!=b.axis_stage_num || a.residual_stage_num!=b.residual_stage_num)
      return false;
    if (a.disps) {
      if (a.grids_num!=mesh.corners_num) return false;
      for (int g=0;g<a.grids_num;++g) {
        const auto &x=a.disps[g],&y=b.disps[g];
        if (x.disps!=y.disps || x.hidden!=y.hidden || x.level!=y.level ||
            x.totdisp!=y.totdisp) return false;
      }
    }
    for (int j=0;j<a.axis_stage_num;++j) {
      const auto &x=a.axis_stage[j],&y=b.axis_stage[j];
      if (x.corner_id!=y.corner_id || x.sample!=y.sample ||
          std::memcmp(x.high,y.high,sizeof(x.high))!=0 ||
          std::memcmp(&x.tangent_z,&y.tangent_z,sizeof(float))!=0) return false;
    }
    for (int j=0;j<a.residual_stage_num;++j) {
      const auto &x=a.residual_stage[j],&y=b.residual_stage[j];
      if (x.corner_id!=y.corner_id || x.sample!=y.sample ||
          std::memcmp(x.high,y.high,sizeof(x.high))!=0 ||
          std::memcmp(x.low,y.low,sizeof(x.low))!=0) return false;
    }
    if (multires_layers::is_effective(a) && a.disps && a.level>0) {
      if (next_sampled.size()>=size_t(data.sampled_layers.size()) ||
          data.sampled_layers[next_sampled.size()]!=&a) return false;
      /* Reject ambiguous directory identities in both generations. */
      for (size_t j=0;j<i;++j) {
        if (multires_layers::is_effective(*old_layers[j]) && old_layers[j]->level>0 &&
            (a.disps==old_layers[j]->disps || b.disps==new_layers[j]->disps))
          return false;
      }
      next_sampled.push_back(&b);
    }
  }
  if (next_sampled.size()!=size_t(data.sampled_layers.size())) return false;
  for (const auto &r:subdiv.rc2_bound_residuals) {
    if (r.ordinal<0 || size_t(r.ordinal)>=old_layers.size() ||
        !r.directory || r.directory!=old_layers[r.ordinal]->disps ||
        !multires_layers::is_effective(*old_layers[r.ordinal]) ||
        !new_layers[r.ordinal]->disps) return false;
  }

  /* The source itself could have been edited after binding, even if the
   * prospective descriptors still point to the same arrays. Certify the
   * copied Axis values and indexed Low terms against the current source
   * before permitting the prepared evaluator to change its references. */
  std::unordered_map<int,int> corner_grid;
  corner_grid.reserve(mesh.corners_num);
  for (int g=0;g<mesh.corners_num;++g) {
    if (source.sculpt_corner_ids[g]<=0 ||
        !corner_grid.emplace(source.sculpt_corner_ids[g],g).second) return false;
  }
  const auto grid_faces=mesh.corner_to_face_map();
  const auto offsets=face_ptex_offset_get(&subdiv);
  if (grid_faces.size()!=mesh.corners_num || offsets.size()!=mesh.faces_num+1 ||
      data.face_ptex_offset.data()!=offsets.data() ||
      data.face_ptex_offset.size()!=offsets.size()) return false;
  size_t axis_count=0,low_count=0;
  bool have_axis_owner=false;
  const auto grid_for=[&](const MultiresSculptLayer &layer,const auto &record) {
    const auto it=corner_grid.find(record.corner_id);
    if (it==corner_grid.end() || !layer.disps || record.sample<0 || record.sample>=area)
      return -1;
    const int g=it->second;
    const auto &grid=layer.disps[g];
    if (!grid.disps || grid.level!=source.totlvl || grid.totdisp!=area ||
        MEM_allocN_len(grid.disps)<size_t(area)*sizeof(float[3]) ||
        std::memcmp(grid.disps[record.sample],record.high,sizeof(record.high))!=0)
      return -1;
    return g;
  };
  for (size_t i=0;i<old_layers.size();++i) {
    const auto &layer=*old_layers[i];
    if (layer.axis_stage_num) {
      if (have_axis_owner) return false;
      have_axis_owner=true;
    }
    for (int j=0;j<layer.axis_stage_num;++j) {
      const auto &r=layer.axis_stage[j];
      const int g=grid_for(layer,r);
      if (g<0) return false;
      if (!multires_layers::is_effective(layer)) continue;
      const int64_t slot=int64_t(g)*area+r.sample;
      const auto it=std::lower_bound(data.axis_shadow.begin(),data.axis_shadow.end(),slot,
          [](const auto &a,int64_t key){return a.slot<key;});
      if (it==data.axis_shadow.end() || it->slot!=slot ||
          std::memcmp(&it->tangent_z,&r.tangent_z,sizeof(float))!=0 ||
          std::memcmp(&data.axis_shadow_strength,&layer.strength,sizeof(float))!=0)
        return false;
      ++axis_count;
    }
    for (int j=0;j<layer.residual_stage_num;++j) {
      const auto &r=layer.residual_stage[j];
      const int g=grid_for(layer,r);
      if (g<0) return false;
      if (!multires_layers::is_effective(layer)) continue;
      const int face=grid_faces[g];
      if (!mesh.faces().index_range().contains(face) || mesh.faces()[face].size()!=4 ||
          !mesh.faces()[face].contains(g) || offsets[face+1]!=offsets[face]+1)
        return false;
      const auto key=std::make_tuple(offsets[face],int(i),uint64_t(g)*area+uint64_t(r.sample));
      const auto &records=subdiv.rc2_bound_residuals;
      const auto it=std::lower_bound(records.begin(),records.end(),key,
          [](const auto &a,const auto &b){return std::tie(a.ptex,a.ordinal,a.slot)<b;});
      if (it==records.end() || std::tie(it->ptex,it->ordinal,it->slot)!=key ||
          it->directory!=layer.disps) return false;
      for (int a=0;a<3;++a) {
        const float value=it->low[a];
        if (std::memcmp(&value,&r.low[a],sizeof(float))!=0) return false;
      }
      ++low_count;
    }
  }
  if (axis_count!=size_t(data.axis_shadow.size()) ||
      low_count!=size_t(subdiv.rc2_bound_residuals.size())) return false;
  int cursor=0;
  const auto &records=subdiv.rc2_bound_residuals;
  for (const auto &range:subdiv.rc2_bound_residual_ranges) {
    if (range.begin!=cursor || range.end<=cursor || range.end>records.size() ||
        range.ptex!=records[cursor].ptex) return false;
    for (int j=cursor;j<range.end;++j) {
      if (records[j].ptex!=range.ptex || records[j].ordinal!=records[cursor].ordinal)
        return false;
    }
    if (range.end<records.size() && records[range.end].ptex==range.ptex &&
        records[range.end].ordinal==records[cursor].ordinal) return false;
    cursor=range.end;
  }
  if (cursor!=records.size()) return false;

  /* Only equivalent, pinned payloads reached this point. The Axis list
   * and range offsets are value-owned; Low directory keys must be rebased
   * together with the sampled layer pointers and the modifier identity. */
  for (int i=0;i<data.sampled_layers.size();++i)
    data.sampled_layers[i]=next_sampled[size_t(i)];
  for (auto &r:subdiv.rc2_bound_residuals)
    r.directory=new_layers[r.ordinal]->disps;
  data.mmd=&target;
  /* The complete pointer exchange is finished. Observation failure
   * only marks the census incomplete, never reverses this private rebind. */
  rc2_refresh_reader_census(data);
  return true;
}

static ReaderCensus::Dependencies rc2_layer_dependencies(const Mesh &mesh,
                                                        const MultiresModifierData &mmd,
                                                        const MultiresSculptLayer &layer,
                                                        const bool whole_stack)
{
  ReaderCensus::Dependencies target;
  /* Query dependencies of the mutable layer, not merely a mesh UID.
   * Aliased directories/pages under a different modifier still match. */
  const auto add_layer = [&](const MultiresSculptLayer &entry) {
    rc2_census_key(target,&entry);
    rc2_census_key(target,entry.axis_stage);
    rc2_census_key(target,entry.residual_stage);
    rc2_census_directory(target,entry.disps,entry.grids_num);
  };
  add_layer(layer);
  /* D4D5A: independent diagnostic for the entire original layer stack.
   * Include the original descriptor identities. Do not interpret absence
   * of overlap as a lease or as coverage of base/channel payload readers. */
  if (whole_stack) {
    rc2_census_key(target,&mesh);
    rc2_census_key(target,&mmd);
    bool active_member = false;
    for (const auto &entry : mmd.sculpt_layers) {
      active_member |= &entry == &layer;
      if (&entry != &layer && target.complete) add_layer(entry);
    }
    target.complete &= active_member;
  }
  return target;
}

bool displacement_observe_multires_readers_rc2(const Subdiv &subdiv,
                                                const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                const MultiresSculptLayer &layer,
                                                MultiresReaderObservation &result,
                                                const bool whole_stack)
{
  result={};
  if (!multires_journal::rc2_reader_census_enabled()) return false;
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  const auto *binding=subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement!=static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data)
    return false;
  const auto &data=*static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (data.subdiv!=&subdiv || !data.reader_generation) return false;
  try {
    auto target = rc2_layer_dependencies(mesh, mmd, layer, whole_stack);
    auto observed=rc2_reader_census().inspect(data.reader_generation,std::move(target));
    result.generation=observed.self_id;
    result.bindings=observed.readers;
    result.registered=observed.self;
    result.complete=observed.complete;
    result.self_matches=observed.self_matches;
    result.same_mesh=data.mesh==&mesh;
    result.same_modifier=data.mmd==&mmd;
    result.matching=std::move(observed.matches);
    return observed.valid && observed.self;
  }
  catch (...) {
    rc2_reader_census().mark_incomplete();
    return false;
  }
}

bool displacement_observe_disjoint_fixture_stack(const Mesh &mesh,
                                                  const MultiresModifierData &mmd,
                                                  const MultiresSculptLayer &layer,
                                                  uint64_t &r_generation)
{
  r_generation = 0;
  if (!multires_journal::rc2_reader_census_enabled()) return false;
  try {
    const auto reader_binding_lock = displacement_lock_multires_fixture_read();
    auto target = rc2_layer_dependencies(mesh, mmd, layer, true);
    const auto receipt = rc2_reader_census().inspect(0, std::move(target));
    if (!receipt.valid || !receipt.complete || receipt.active_batches != 0 ||
        !receipt.matches.empty() || receipt.readers > 1) {
      return false;
    }
    r_generation = receipt.sole_generation;
    return true;
  }
  catch (...) {
    rc2_reader_census().mark_incomplete();
    return false;
  }
}

bool displacement_store_disjoint_fixture_stack(const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                const MultiresSculptLayer &layer,
                                                uint64_t expected_generation,
                                                bool (*store)(void *) noexcept,
                                                void *store_data)
{
  if (!store || !multires_journal::rc2_reader_census_enabled()) return false;
  try {
    const auto reader_binding_lock = displacement_lock_multires_fixture_read();
    auto target = rc2_layer_dependencies(mesh, mmd, layer, true);
    return rc2_reader_census().store_if_disjoint(
        std::move(target), expected_generation, [&]() noexcept { return store(store_data); });
  }
  catch (...) {
    return false;
  }
}

bool displacement_reader_generation_rc2(uint64_t generation, bool &registered, bool &complete)
{
  registered=false;
  complete=false;
  if (!generation || !multires_journal::rc2_reader_census_enabled()) return false;
  try {
    const auto receipt=rc2_reader_census().inspect(generation,{});
    registered=receipt.self;
    complete=receipt.complete;
    return receipt.valid;
  }
  catch (...) {
    rc2_reader_census().mark_incomplete();
    return false;
  }
}

bool displacement_borrows_multires_mesh(const Subdiv &subdiv, const Mesh &mesh)
{
  const Displacement *displacement = subdiv.displacement_evaluator;
  if (!displacement || displacement->eval_displacement != static_cast<decltype(displacement->eval_displacement)>(eval_displacement) ||
      !displacement->user_data) {
    return false;
  }
  const auto &data = *static_cast<const MultiresDisplacementData *>(displacement->user_data);
  return data.subdiv == &subdiv && data.mesh == &mesh && !data.borrowed_native_shadow;
}

bool displacement_matches_native_publication(const Displacement *displacement,
                                              const Subdiv &subdiv,
                                              const Mesh &mesh,
                                              const MultiresModifierData &mmd)
{
  if (!displacement || displacement->eval_displacement != static_cast<decltype(displacement->eval_displacement)>(eval_displacement) ||
      !displacement->user_data) {
    return false;
  }
  const auto &data = *static_cast<const MultiresDisplacementData *>(displacement->user_data);
  return data.subdiv == &subdiv && data.mesh == &mesh && data.mmd == &mmd &&
         !data.borrowed_native_shadow && data.sampled_layers.is_empty() &&
         data.grid_size == grid_size_from_level(mmd.totlvl) &&
         data.top_level == mmd.totlvl &&
         data.texture.matches(multires_texture_evaluation(mesh, mmd)) &&
         data.mdisps && data.mdisps == CustomData_get_layer(&mesh.corner_data, CD_MDISPS) &&
         data.masks == CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK) &&
         data.faces.size() == mesh.faces_num;
}

bool displacement_matches_shape_key_binding(const Subdiv &subdiv,
                                            const Mesh &mesh,
                                            const MultiresModifierData &mmd,
                                            const float4x4 &texture_matrix,
                                            const char **r_reason)
{
  /* F18: report the first failed binding predicate without relaxing it,
   * touching stale borrowed storage or rebuilding an evaluator. */
  const auto reject = [&](const char *reason) {
    if (r_reason) {
      *r_reason = reason;
    }
    return false;
  };
  if (r_reason) {
    *r_reason = "match";
  }
  const Displacement *displacement = subdiv.displacement_evaluator;
  if (!displacement || displacement->eval_displacement != static_cast<decltype(displacement->eval_displacement)>(eval_displacement) ||
      !displacement->user_data)
  {
    return reject("displacement_type");
  }
  /* A legacy binding match proves neither the Axis/Low composition nor
   * its correction dependencies. Never promote it to a reusable view. */
  if (multires_layers::correction_stage_present(mmd)) {
    return reject("unresolved_corrections");
  }
  if (mmd.totlvl <= 0 || mmd.totlvl > 13) {
    return reject("level");
  }
  if (CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS)) {
    return reject("external_storage");
  }
  const auto &data = *static_cast<const MultiresDisplacementData *>(displacement->user_data);
  const OffsetIndices faces = mesh.faces();
  const Span<int> offsets = subdiv.cache_.face_ptex_offset;
  if (!data.is_initialized) return reject("not_initialized");
  if (data.borrowed_native_shadow) return reject("native_shadow");
  if (!data.high_sample_layers.empty()) return reject("retained_high_snapshot");
  if (data.subdiv != &subdiv) return reject("subdiv_identity");
  if (data.mesh != &mesh) return reject("mesh_identity");
  if (data.mmd != &mmd) return reject("modifier_identity");
  if (data.grid_size != grid_size_from_level(mmd.totlvl) || data.top_level != mmd.totlvl) {
    return reject("grid_level");
  }
  if (!data.texture.matches(multires_texture_evaluation(mesh, mmd))) {
    return reject("texture_controls");
  }
  if (!data.mdisps || data.mdisps != CustomData_get_layer(&mesh.corner_data, CD_MDISPS)) {
    return reject("displacement_directory");
  }
  if (data.masks != CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) {
    return reject("mask_directory");
  }
  if (data.faces.data().data() != faces.data().data() || data.faces.size() != faces.size()) {
    return reject("face_directory");
  }
  if (offsets.size() != faces.size() + 1 ||
      data.face_ptex_offset.data() != offsets.data() ||
      data.face_ptex_offset.size() != offsets.size())
  {
    return reject("ptex_directory");
  }
  for (int col = 0; col < 4; ++col) {
    for (int row = 0; row < 4; ++row) {
      if (data.texture_matrix[col][row] != texture_matrix[col][row]) {
        return reject("texture_matrix");
      }
    }
  }
  /* Compare owned PTEX mapping to current layout; do not dereference an old
   * layer pointer or a borrowed face/offset array to validate its lifetime. */
  int cursor = 0;
  for (int face : faces.index_range()) {
    if (offsets[face] != cursor) {
      return reject("ptex_offset");
    }
    const int count = faces[face].size() == 4 ? 1 : faces[face].size();
    for (int corner = 0; corner < count; ++corner) {
      if (cursor >= data.ptex_face_corner.size() ||
          data.ptex_face_corner[cursor].face_index != face ||
          data.ptex_face_corner[cursor].corner != corner)
      {
        return reject("ptex_corner");
      }
      ++cursor;
    }
  }
  if (cursor != data.ptex_face_corner.size() || offsets.last() != cursor) {
    return reject("ptex_extent");
  }
  int sampled = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) == 0 || !std::isfinite(layer.strength) ||
        std::abs(layer.strength) < 1e-6f || layer.disps == nullptr || layer.level <= 0)
    {
      continue;
    }
    if (sampled >= data.sampled_layers.size() || data.sampled_layers[sampled] != &layer) {
      return reject("layer_membership");
    }
    ++sampled;
  }
  if (sampled != data.sampled_layers.size()) {
    return reject("layer_count");
  }
  return true;
}

void displacement_free_prepared(Displacement *displacement)
{
  if (displacement) {
    if (displacement->free) {
      displacement->free(displacement);
    }
    MEM_delete(displacement);
  }
}

Displacement *displacement_prepare_native_publication(Subdiv &subdiv,
                                                       const Mesh &mesh,
                                                       const MultiresModifierData &mmd,
                                                       const float4x4 &texture_matrix)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  if (!mmd.sculpt_layers.is_empty() || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled || mmd.totlvl <= 0 ||
      mmd.sculptlvl != mmd.totlvl || !subdiv.topology_refiner ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS) ||
      !displacement_matches_native_publication(subdiv.displacement_evaluator, subdiv, mesh, mmd)) {
    return nullptr;
  }
  std::unique_ptr<Displacement, decltype(&displacement_free_prepared)> next(
      displacement_build_multires_binding(subdiv, mesh, mmd, texture_matrix),
      &displacement_free_prepared);
  if (!displacement_matches_native_publication(next.get(), subdiv, mesh, mmd)) {
    return nullptr;
  }
  return next.release();
}

bool displacement_attach_native_shadow(Subdiv *subdiv,
                                       const Mesh *mesh,
                                       const MultiresModifierData *mmd,
                                       const MDisps *grids,
                                       const int grids_num)
{
  const auto reader_binding_lock = displacement_lock_multires_fixture_read();
  if (!subdiv || subdiv->displacement_evaluator || !mesh || !mmd || !grids ||
      grids_num <= 0 || grids_num != mesh->corners_num ||
      mmd->totlvl <= 0 || mmd->totlvl > 13 || mmd->sculptlvl != mmd->totlvl ||
      !mmd->sculpt_layers.is_empty() || mmd->sculpt_displacement_enabled ||
      mmd->sculpt_shrinkwrap_enabled ||
      /* Legacy API is non-const but only reads the layer flag. */
      CustomData_external_test(const_cast<CustomData *>(&mesh->corner_data), CD_MDISPS))
  {
    return false;
  }
  const int side = grid_size_from_level(mmd->totlvl);
  if (side < 2) {
    return false;
  }
  for (int i = 0; i < grids_num; ++i) {
    if (!grids[i].disps || grids[i].level != mmd->totlvl ||
        int64_t(grids[i].totdisp) != int64_t(side) * side)
    {
      return false;
    }
  }
  Displacement *displacement = displacement_build_multires_binding(
      *subdiv, *mesh, *mmd, float4x4::identity());
  auto &data = *static_cast<MultiresDisplacementData *>(displacement->user_data);
  data.mdisps = grids;
  data.borrowed_native_shadow = true;
  rc2_refresh_reader_census(data);
  subdiv->displacement_evaluator = displacement;
  return true;
}

bool displacement_multires_texture_sample_masked_r12(Subdiv &subdiv,
                                                      const int ptex_face_index,
                                                      const float u,
                                                      const float v,
                                                      float &r_delta)
{
  r_delta = 0.0f;
  const Displacement *binding = subdiv.displacement_evaluator;
  if (!binding || binding->eval_displacement != static_cast<decltype(binding->eval_displacement)>(eval_displacement) || !binding->user_data) {
    return false;
  }
  const auto &data = *static_cast<const MultiresDisplacementData *>(binding->user_data);
  if (!data.is_initialized || data.subdiv != &subdiv || data.borrowed_native_shadow ||
      !data.mesh || !data.mdisps || !std::isfinite(u) || !std::isfinite(v) ||
      u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f ||
      ptex_face_index < 0 || ptex_face_index >= data.ptex_face_corner.size() ||
      data.mdisps != CustomData_get_layer(&data.mesh->corner_data, CD_MDISPS) ||
      data.masks != CustomData_get_layer(&data.mesh->corner_data, CD_GRID_PAINT_MASK) ||
      MEM_allocN_len(data.mdisps) < size_t(data.mesh->corners_num) * sizeof(MDisps)) {
    return false;
  }
  const OffsetIndices faces = data.mesh->faces();
  if (data.faces.data().data() != faces.data().data() || data.faces.size() != faces.size()) {
    return false;
  }
  const PolyCornerIndex &owner = data.ptex_face_corner[ptex_face_index];
  if (owner.face_index < 0 || owner.face_index >= faces.size()) {
    return false;
  }
  const IndexRange face = faces[owner.face_index];
  if (face.is_empty() || owner.corner < 0 || owner.corner >= face.size() ||
      (face.size() == 4 && owner.corner != 0) || face.one_after_last() > data.mesh->corners_num) {
    return false;
  }
  if (!data.texture.active) {
    return true;
  }
  const MDisps *grid = nullptr;
  float grid_u, grid_v;
  displacement_get_grid_and_coord(*binding, ptex_face_index, u, v, &grid, grid_u, grid_v);
  const float raw = multires_texture_displacement_sample(
      data.texture, subdiv, ptex_face_index, u, v, &data.texture_matrix);
  if (!std::isfinite(raw)) {
    return false;
  }
  if (raw == 0.0f) {
    r_delta = raw;
    return true;
  }
  float influence;
  if (!texture_mask_influence_r12(data, grid - data.mdisps, grid_u, grid_v, influence)) {
    return false;
  }
  r_delta = raw * influence;
  return std::isfinite(r_delta);
}

const float4x4 *displacement_multires_texture_matrix(const Subdiv &subdiv)
{
  const Displacement *displacement = subdiv.displacement_evaluator;
  if (!displacement || displacement->eval_displacement !=
      static_cast<decltype(displacement->eval_displacement)>(eval_displacement)) {
    return nullptr;
  }
  return &static_cast<const MultiresDisplacementData *>(displacement->user_data)->texture_matrix;
}

}  // namespace blender::bke::subdiv
