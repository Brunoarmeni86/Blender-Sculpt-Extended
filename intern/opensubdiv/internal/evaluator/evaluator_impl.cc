/* SPDX-FileCopyrightText: 2018 Blender Foundation
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Author: Sergey Sharybin. */

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <cstdint>

/* MULTIRES_EVALUATOR_TRACE_V01: startup diagnostics, no per-sample timers. */
namespace blender::opensubdiv::trace_v01 {
class Scope {
  using Clock = std::chrono::steady_clock;
  const void *refiner_;
  bool enabled_;
  Clock::time_point start_, last_;
 public:
  explicit Scope(const void *refiner) : refiner_(refiner)
  {
    const char *path = std::getenv("BLENDER_SCULPT_COLD_START_LOG");
    enabled_ = path && path[0];
    if (enabled_) {
      start_ = last_ = Clock::now();
      std::printf("[MULTIRES_EVALUATOR_TRACE_V01] event=BEGIN scope=OSD_CREATE id=%p refiner=%p\n",
                  static_cast<void *>(this), refiner_);
      last_ = Clock::now();
    }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  void mark(const char *stage)
  {
    if (!enabled_) return;
    const auto now = Clock::now();
    std::printf("[MULTIRES_EVALUATOR_TRACE_V01] event=STAGE scope=OSD_CREATE id=%p "
                "refiner=%p stage=%s dt_ms=%.3f total_ms=%.3f\n",
                static_cast<void *>(this), refiner_, stage,
                std::chrono::duration<double, std::milli>(now-last_).count(),
                std::chrono::duration<double, std::milli>(now-start_).count());
    last_ = Clock::now();
  }
  ~Scope()
  {
    if (enabled_) {
      std::printf("[MULTIRES_EVALUATOR_TRACE_V01] event=END scope=OSD_CREATE id=%p "
                  "refiner=%p total_ms=%.3f\n",
                  static_cast<void *>(this), refiner_,
                  std::chrono::duration<double, std::milli>(Clock::now()-start_).count());
    }
  }
};
}  // namespace blender::opensubdiv::trace_v01

#ifdef _MSC_VER
#  include <iso646.h>
#endif

#include <opensubdiv/far/patchMap.h>
#include <opensubdiv/far/patchTable.h>
#include <opensubdiv/far/patchTableFactory.h>
#include <opensubdiv/osd/mesh.h>
#include <opensubdiv/osd/types.h>
#include <opensubdiv/version.h>

#include "internal/evaluator/eval_output_cpu.h"
#include "internal/evaluator/eval_output_gpu.h"
#include "internal/evaluator/evaluator_cache_impl.h"
#include "internal/evaluator/patch_map.h"
#include "opensubdiv_evaluator.hh"
#include "opensubdiv_evaluator_capi.hh"
#include "opensubdiv_topology_refiner.hh"

using OpenSubdiv::Far::PatchTable;
using OpenSubdiv::Far::PatchTableFactory;
using OpenSubdiv::Far::StencilTable;
using OpenSubdiv::Far::StencilTableFactory;
using OpenSubdiv::Far::StencilTableReal;
using OpenSubdiv::Far::TopologyRefiner;
using OpenSubdiv::Osd::PatchArray;
using OpenSubdiv::Osd::PatchCoord;

namespace blender::opensubdiv {

// Array implementation which stores small data on stack (or, rather, in the class itself).
template<typename T, int kNumMaxElementsOnStack> class StackOrHeapArray {
 public:
  StackOrHeapArray()
      : num_elements_(0),
        heap_elements_(nullptr),
        num_heap_elements_(0),
        effective_elements_(nullptr)
  {
  }

  explicit StackOrHeapArray(int size) : StackOrHeapArray()
  {
    resize(size);
  }

  ~StackOrHeapArray()
  {
    delete[] heap_elements_;
  }

  int size() const
  {
    return num_elements_;
  };

  T *data()
  {
    return effective_elements_;
  }

  void resize(int num_elements)
  {
    const int old_num_elements = num_elements_;
    num_elements_ = num_elements;
    // Early output if allcoation size did not change, or allocation size is smaller.
    // We never re-allocate, sacrificing some memory over performance.
    if (old_num_elements >= num_elements) {
      return;
    }
    // Simple case: no previously allocated buffer, can simply do one allocation.
    if (effective_elements_ == nullptr) {
      effective_elements_ = allocate(num_elements);
      return;
    }
    // Make new allocation, and copy elements if needed.
    T *old_buffer = effective_elements_;
    effective_elements_ = allocate(num_elements);
    if (old_buffer != effective_elements_) {
      memcpy(
          effective_elements_, old_buffer, sizeof(T) * std::min(old_num_elements, num_elements));
    }
    if (old_buffer != stack_elements_) {
      delete[] old_buffer;
    }
  }

 protected:
  T *allocate(int num_elements)
  {
    if (num_elements < kNumMaxElementsOnStack) {
      return stack_elements_;
    }
    heap_elements_ = new T[num_elements];
    return heap_elements_;
  }

  // Number of elements in the buffer.
  int num_elements_;

  // Elements which are allocated on a stack (or, rather, in the same allocation as the buffer
  // itself).
  // Is used as long as buffer is smaller than kNumMaxElementsOnStack.
  T stack_elements_[kNumMaxElementsOnStack];

  // Heap storage for buffer larger than kNumMaxElementsOnStack.
  T *heap_elements_;
  int num_heap_elements_;

  // Depending on the current buffer size points to rither stack_elements_ or heap_elements_.
  T *effective_elements_;
};

// 32 is a number of inner vertices along the patch size at subdivision level 6.
using StackOrHeapPatchCoordArray = StackOrHeapArray<PatchCoord, 32 * 32>;

static void convertPatchCoordsToArray(const OpenSubdiv_PatchCoord *patch_coords,
                                      const int num_patch_coords,
                                      const PatchMap *patch_map,
                                      StackOrHeapPatchCoordArray *array)
{
  array->resize(num_patch_coords);
  const char *root_env = std::getenv("BLENDER_OPENSUBDIV_PATCH_ROOT_FAST_S05");
  const bool root_fast = root_env && root_env[0] == '1' && root_env[1] == '\0';
  if (!root_fast) {
    for (int i = 0; i < num_patch_coords; ++i) {
      const PatchTable::PatchHandle *handle = patch_map->FindPatch(
          patch_coords[i].ptex_face, patch_coords[i].u, patch_coords[i].v);
      (array->data())[i] = PatchCoord(*handle, patch_coords[i].u, patch_coords[i].v);
    }
    return;
  }
  /* Reuse only a root whose four children are the same leaf. Adaptive
   * faces still use the original quadtree query. This cache is local to
   * one conversion; it never survives a batch or evaluator replacement. */
  const char *trace_env = std::getenv("BLENDER_OPENSUBDIV_PATCH_ROOT_TRACE_S05");
  const bool trace = trace_env && trace_env[0] == '1' && trace_env[1] == '\0';
  const auto start = trace ? std::chrono::steady_clock::now() :
                             std::chrono::steady_clock::time_point{};
  int previous_face = -1;
  bool have_face = false;
  const PatchTable::PatchHandle *root = nullptr;
  int root_hits = 0;
  for (int i = 0; i < num_patch_coords; ++i) {
    const OpenSubdiv_PatchCoord &coord = patch_coords[i];
    if (!have_face || previous_face != coord.ptex_face) {
      previous_face = coord.ptex_face;
      have_face = true;
      root = patch_map->FindUniformFacePatch(previous_face);
    }
    const bool hit = root && coord.u >= 0.0f && coord.u <= 1.0f &&
                     coord.v >= 0.0f && coord.v <= 1.0f;
    const PatchTable::PatchHandle *handle = hit ?
        root : patch_map->FindPatch(coord.ptex_face, coord.u, coord.v);
    (array->data())[i] = PatchCoord(*handle, coord.u, coord.v);
    if (trace && hit) { ++root_hits; }
  }
  if (trace) {
    std::printf("[OPENSUBDIV_S05_ROOT] points=%d root_hits=%d conversion_ms=%.3f\n",
                num_patch_coords, root_hits,
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count());
  }
}

////////////////////////////////////////////////////////////////////////////////
// Evaluator wrapper for anonymous API.

EvalOutputAPI::EvalOutputAPI(EvalOutput *implementation, PatchMap *patch_map)
    : patch_map_(patch_map), implementation_(implementation)
{
}

EvalOutputAPI::~EvalOutputAPI()
{
  delete implementation_;
}

void EvalOutputAPI::setSettings(const OpenSubdiv_EvaluatorSettings *settings)
{
  implementation_->updateSettings(settings);
}

void EvalOutputAPI::setCoarsePositions(const float *positions,
                                       const int start_vertex_index,
                                       const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  implementation_->updateData(positions, start_vertex_index, num_vertices);
}

void EvalOutputAPI::setVaryingData(const float *varying_data,
                                   const int start_vertex_index,
                                   const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  implementation_->updateVaryingData(varying_data, start_vertex_index, num_vertices);
}

void EvalOutputAPI::setVertexData(const float *vertex_data,
                                  const int start_vertex_index,
                                  const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  implementation_->updateVertexData(vertex_data, start_vertex_index, num_vertices);
}

void EvalOutputAPI::setFaceVaryingData(const int face_varying_channel,
                                       const float *face_varying_data,
                                       const int start_vertex_index,
                                       const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  implementation_->updateFaceVaryingData(
      face_varying_channel, face_varying_data, start_vertex_index, num_vertices);
}

void EvalOutputAPI::setCoarsePositionsFromBuffer(const void *buffer,
                                                 const int start_offset,
                                                 const int stride,
                                                 const int start_vertex_index,
                                                 const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  const unsigned char *current_buffer = (unsigned char *)buffer;
  current_buffer += start_offset;
  for (int i = 0; i < num_vertices; ++i) {
    const int current_vertex_index = start_vertex_index + i;
    implementation_->updateData(
        reinterpret_cast<const float *>(current_buffer), current_vertex_index, 1);
    current_buffer += stride;
  }
}

void EvalOutputAPI::setVaryingDataFromBuffer(const void *buffer,
                                             const int start_offset,
                                             const int stride,
                                             const int start_vertex_index,
                                             const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  const unsigned char *current_buffer = (unsigned char *)buffer;
  current_buffer += start_offset;
  for (int i = 0; i < num_vertices; ++i) {
    const int current_vertex_index = start_vertex_index + i;
    implementation_->updateVaryingData(
        reinterpret_cast<const float *>(current_buffer), current_vertex_index, 1);
    current_buffer += stride;
  }
}

void EvalOutputAPI::setFaceVaryingDataFromBuffer(const int face_varying_channel,
                                                 const void *buffer,
                                                 const int start_offset,
                                                 const int stride,
                                                 const int start_vertex_index,
                                                 const int num_vertices)
{
  // TODO(sergey): Add sanity check on indices.
  const unsigned char *current_buffer = (unsigned char *)buffer;
  current_buffer += start_offset;
  for (int i = 0; i < num_vertices; ++i) {
    const int current_vertex_index = start_vertex_index + i;
    implementation_->updateFaceVaryingData(face_varying_channel,
                                           reinterpret_cast<const float *>(current_buffer),
                                           current_vertex_index,
                                           1);
    current_buffer += stride;
  }
}

void EvalOutputAPI::refine()
{
  implementation_->refine();
}

void EvalOutputAPI::evaluateLimit(const int ptex_face_index,
                                  float face_u,
                                  float face_v,
                                  float P[3],
                                  float dPdu[3],
                                  float dPdv[3])
{
  assert(face_u >= 0.0f);
  assert(face_u <= 1.0f);
  assert(face_v >= 0.0f);
  assert(face_v <= 1.0f);
  const PatchTable::PatchHandle *handle = patch_map_->FindPatch(ptex_face_index, face_u, face_v);
  PatchCoord patch_coord(*handle, face_u, face_v);
  if (dPdu != nullptr || dPdv != nullptr) {
    implementation_->evalPatchesWithDerivatives(&patch_coord, 1, P, dPdu, dPdv);
  }
  else {
    implementation_->evalPatches(&patch_coord, 1, P);
  }
}

void EvalOutputAPI::evaluateVarying(const int ptex_face_index,
                                    float face_u,
                                    float face_v,
                                    float varying[3])
{
  assert(face_u >= 0.0f);
  assert(face_u <= 1.0f);
  assert(face_v >= 0.0f);
  assert(face_v <= 1.0f);
  const PatchTable::PatchHandle *handle = patch_map_->FindPatch(ptex_face_index, face_u, face_v);
  PatchCoord patch_coord(*handle, face_u, face_v);
  implementation_->evalPatchesVarying(&patch_coord, 1, varying);
}

void EvalOutputAPI::evaluateVertexData(const int ptex_face_index,
                                       float face_u,
                                       float face_v,
                                       float vertex_data[])
{
  assert(face_u >= 0.0f);
  assert(face_u <= 1.0f);
  assert(face_v >= 0.0f);
  assert(face_v <= 1.0f);
  const PatchTable::PatchHandle *handle = patch_map_->FindPatch(ptex_face_index, face_u, face_v);
  PatchCoord patch_coord(*handle, face_u, face_v);
  implementation_->evalPatchesVertexData(&patch_coord, 1, vertex_data);
}

void EvalOutputAPI::evaluateFaceVarying(const int face_varying_channel,
                                        const int ptex_face_index,
                                        float face_u,
                                        float face_v,
                                        float face_varying[2])
{
  assert(face_u >= 0.0f);
  assert(face_u <= 1.0f);
  assert(face_v >= 0.0f);
  assert(face_v <= 1.0f);
  const PatchTable::PatchHandle *handle = patch_map_->FindPatch(ptex_face_index, face_u, face_v);
  PatchCoord patch_coord(*handle, face_u, face_v);
  implementation_->evalPatchesFaceVarying(face_varying_channel, &patch_coord, 1, face_varying);
}

void EvalOutputAPI::evaluatePatchesLimit(const OpenSubdiv_PatchCoord *patch_coords,
                                         const int num_patch_coords,
                                         float *P,
                                         float *dPdu,
                                         float *dPdv)
{
  StackOrHeapPatchCoordArray patch_coords_array;
  convertPatchCoordsToArray(patch_coords, num_patch_coords, patch_map_, &patch_coords_array);
  if (dPdu != nullptr || dPdv != nullptr) {
    implementation_->evalPatchesWithDerivatives(
        patch_coords_array.data(), num_patch_coords, P, dPdu, dPdv);
  }
  else {
    implementation_->evalPatches(patch_coords_array.data(), num_patch_coords, P);
  }
}

void EvalOutputAPI::getPatchMap(blender::gpu::VertBuf *patch_map_handles,
                                blender::gpu::VertBuf *patch_map_quadtree,
                                int *min_patch_face,
                                int *max_patch_face,
                                int *max_depth,
                                int *patches_are_triangular)
{
  *min_patch_face = patch_map_->getMinPatchFace();
  *max_patch_face = patch_map_->getMaxPatchFace();
  *max_depth = patch_map_->getMaxDepth();
  *patches_are_triangular = patch_map_->getPatchesAreTriangular();

  const std::vector<PatchTable::PatchHandle> &handles = patch_map_->getHandles();
  // TODO(jbakker): should these be SSBO's they are never bound as vertex buffers.
  GPU_vertbuf_data_alloc(*patch_map_handles, handles.size());
  MutableSpan<PatchTable::PatchHandle> buffer_handles =
      patch_map_handles->data<PatchTable::PatchHandle>();
  memcpy(buffer_handles.data(), handles.data(), sizeof(PatchTable::PatchHandle) * handles.size());

  const std::vector<PatchMap::QuadNode> &quadtree = patch_map_->nodes();
  GPU_vertbuf_data_alloc(*patch_map_quadtree, quadtree.size());
  MutableSpan<PatchMap::QuadNode> buffer_nodes = patch_map_quadtree->data<PatchMap::QuadNode>();
  memcpy(buffer_nodes.data(), quadtree.data(), sizeof(PatchMap::QuadNode) * quadtree.size());
}

gpu::StorageBuf *EvalOutputAPI::create_patch_arrays_buf()
{
  return implementation_->create_patch_arrays_buf();
}

gpu::StorageBuf *EvalOutputAPI::get_patch_index_buf()
{
  return implementation_->get_patch_index_buf();
}

gpu::StorageBuf *EvalOutputAPI::get_patch_param_buf()
{
  return implementation_->get_patch_param_buf();
}

gpu::VertBuf *EvalOutputAPI::get_source_buf()
{
  return implementation_->get_source_buf();
}

gpu::VertBuf *EvalOutputAPI::get_source_data_buf()
{
  return implementation_->get_source_data_buf();
}

gpu::StorageBuf *EvalOutputAPI::create_face_varying_patch_array_buf(const int face_varying_channel)
{
  return implementation_->create_face_varying_patch_array_buf(face_varying_channel);
}

gpu::StorageBuf *EvalOutputAPI::get_face_varying_patch_index_buf(const int face_varying_channel)
{
  return implementation_->get_face_varying_patch_index_buf(face_varying_channel);
}

gpu::StorageBuf *EvalOutputAPI::get_face_varying_patch_param_buf(const int face_varying_channel)
{
  return implementation_->get_face_varying_patch_param_buf(face_varying_channel);
}

gpu::VertBuf *EvalOutputAPI::get_face_varying_source_buf(const int face_varying_channel)
{
  return implementation_->get_face_varying_source_buf(face_varying_channel);
}

int EvalOutputAPI::get_face_varying_source_offset(const int face_varying_channel) const
{
  return implementation_->get_face_varying_source_offset(face_varying_channel);
}

bool EvalOutputAPI::hasVertexData() const
{
  return implementation_->hasVertexData();
}

/* S02: immutable Far assets for one exact, already refined descriptor.
 * Backend buffer ownership remains inside each individual EvalOutput.
 * The weak refiner entry cannot prolong these assets after all evaluators die. */
struct PreparedStencilDeleteS02 {
  void operator()(const StencilTable *table) const
  {
    static_assert(std::is_base_of_v<StencilTableReal<float>, StencilTable>);
    delete reinterpret_cast<const StencilTableReal<float> *>(table);
  }
};
using PreparedStencilOwnerS02 = std::unique_ptr<const StencilTable, PreparedStencilDeleteS02>;

struct PreparedEvaluatorAssetsS02 {
  const TopologyRefiner *refiner = nullptr;
  int level = 0;
  bool adaptive = false;
  int refined_levels = 0;
  PreparedStencilOwnerS02 vertex, varying;
  std::vector<PreparedStencilOwnerS02> face_varying;
  std::vector<const StencilTable *> face_varying_views;
  std::unique_ptr<const PatchTable> patches;
  std::unique_ptr<PatchMap> map;
};

/* Logical additional Far stencil payload only, not a process memory cap.
 * Stop accumulating before overflow and decline retention of large tables. */
static bool can_retain_far_stencils_s02(const StencilTable *vertex,
                                         const StencilTable *varying,
                                         const std::vector<const StencilTable *> &channels)
{
  constexpr size_t budget = 16 * 1024 * 1024;
  size_t remaining = budget;
  const auto consume = [&](const StencilTable *table) {
    if (!table) { return true; }
    const auto charge = [&](const size_t count, const size_t element_size) {
      if (count > remaining / element_size) { return false; }
      remaining -= count * element_size;
      return true;
    };
    return charge(table->GetSizes().size(), sizeof(int)) &&
           charge(table->GetOffsets().size(), sizeof(int)) &&
           charge(table->GetControlIndices().size(), sizeof(int)) &&
           charge(table->GetWeights().size(), sizeof(float));
  };
  if (!consume(vertex) || !consume(varying)) { return false; }
  for (const StencilTable *channel : channels) {
    if (!consume(channel)) { return false; }
  }
  return true;
}

static std::unique_ptr<EvalOutputAPI::EvalOutput> make_backend_s02(
    const StencilTable *vertex,
    const StencilTable *varying,
    const std::vector<const StencilTable *> &channels,
    const PatchTable *patches,
    const eOpenSubdivEvaluator type,
    OpenSubdiv_EvaluatorCache *cache)
{
  if (type == OPENSUBDIV_EVALUATOR_GPU) {
    GpuEvalOutput::EvaluatorCache *gpu_cache = nullptr;
    if (cache) {
      gpu_cache = static_cast<GpuEvalOutput::EvaluatorCache *>(cache->impl->eval_cache);
    }
    return std::make_unique<GpuEvalOutput>(vertex, varying, channels, 2, patches, gpu_cache);
  }
  return std::make_unique<CpuEvalOutput>(vertex, varying, channels, 2, patches);
}

}  // namespace blender::opensubdiv

OpenSubdiv_Evaluator::OpenSubdiv_Evaluator()
    : eval_output(nullptr), patch_map(nullptr), patch_table(nullptr)
{
}

OpenSubdiv_Evaluator::~OpenSubdiv_Evaluator()
{
  delete eval_output;
  if (!prepared_assets) {
    delete patch_map;
    delete patch_table;
  }
  /* The shared owner is released after the numeric wrapper is destroyed. */
}

OpenSubdiv_Evaluator *openSubdiv_createEvaluatorFromTopologyRefiner(
    blender::opensubdiv::TopologyRefinerImpl *topology_refiner,
    eOpenSubdivEvaluator evaluator_type,
    OpenSubdiv_EvaluatorCache *evaluator_cache_descr,
    const bool request_prepared_cpu_assets_s02)
{
  using namespace blender::opensubdiv;
  blender::opensubdiv::trace_v01::Scope eval_trace(topology_refiner);
  std::lock_guard creation_lock(topology_refiner->evaluator_creation_mutex);
  TopologyRefiner *refiner = topology_refiner->topology_refiner;
  if (refiner == nullptr) {
    // Happens on bad topology.
    return nullptr;
  }
  // TODO(sergey): Base this on actual topology.
  const bool has_varying_data = false;
  const int num_face_varying_channels = refiner->GetNumFVarChannels();
  const bool has_face_varying_data = (num_face_varying_channels != 0);
  const int level = topology_refiner->settings.level;
  const bool is_adaptive = topology_refiner->settings.is_adaptive;
  // Common settings for stencils and patches.
  const bool stencil_generate_intermediate_levels = is_adaptive;
  const bool stencil_generate_offsets = true;
  const bool use_inf_sharp_patch = true;
  /* More than one numeric evaluator can share the same fixed topology.
   * OpenSubdiv rejects a second refinement; reuse the existing levels only
   * when their stored options match this descriptor. Never Unrefine a live
   * shared topology to satisfy a different evaluator. */
  const bool already_refined = refiner->GetNumLevels() > 1;
  bool compatible_refinement = true;
  if (is_adaptive) {
    TopologyRefiner::AdaptiveOptions options(level);
    options.considerFVarChannels = has_face_varying_data;
    options.useInfSharpPatch = use_inf_sharp_patch;
    if (!already_refined) {
      refiner->RefineAdaptive(options);
    }
    else {
      const TopologyRefiner::AdaptiveOptions existing = refiner->GetAdaptiveOptions();
      compatible_refinement = !refiner->IsUniform() &&
          existing.isolationLevel == options.isolationLevel &&
          existing.secondaryLevel == options.secondaryLevel &&
          existing.useSingleCreasePatch == options.useSingleCreasePatch &&
          existing.useInfSharpPatch == options.useInfSharpPatch &&
          existing.considerFVarChannels == options.considerFVarChannels &&
          existing.orderVerticesFromFacesFirst == options.orderVerticesFromFacesFirst;
    }
  }
  else {
    TopologyRefiner::UniformOptions options(level);
    if (!already_refined) {
      refiner->RefineUniform(options);
    }
    else {
      const TopologyRefiner::UniformOptions existing = refiner->GetUniformOptions();
      compatible_refinement = refiner->IsUniform() &&
          existing.refinementLevel == options.refinementLevel &&
          existing.orderVerticesFromFacesFirst == options.orderVerticesFromFacesFirst &&
          existing.fullTopologyInLastLevel == options.fullTopologyInLastLevel;
    }
  }
  if (!compatible_refinement) {
    std::fprintf(stderr, "[OPENSUBDIV_EVALUATOR] Incompatible existing refinement; "
                         "shared topology retained unchanged\n");
    return nullptr;
  }
  eval_trace.mark(already_refined ? "topology_reuse" : "topology_refine");
  const char *prepared_env = std::getenv("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02");
  const bool explicit_prepared = prepared_env && prepared_env[0] == '1' &&
                                 prepared_env[1] == '\0';
  const bool use_prepared = evaluator_type == OPENSUBDIV_EVALUATOR_CPU &&
                            (prepared_env ? explicit_prepared : request_prepared_cpu_assets_s02);
  if (use_prepared && already_refined) {
    auto assets = topology_refiner->prepared_cpu_assets.lock();
    if (assets && assets->refiner == refiner && assets->level == level &&
        assets->adaptive == is_adaptive && assets->refined_levels == refiner->GetNumLevels() &&
        assets->face_varying_views.size() == size_t(num_face_varying_channels)) {
      auto output = make_backend_s02(assets->vertex.get(), assets->varying.get(),
                                     assets->face_varying_views, assets->patches.get(),
                                     evaluator_type, evaluator_cache_descr);
      auto evaluator = std::make_unique<OpenSubdiv_Evaluator>();
      evaluator->type = evaluator_type;
      evaluator->eval_output = new EvalOutputAPI(output.get(), assets->map.get());
      output.release();
      evaluator->prepared_assets = std::move(assets);
      evaluator->patch_map = evaluator->prepared_assets->map.get();
      evaluator->patch_table = evaluator->prepared_assets->patches.get();
      eval_trace.mark("prepared_assets_reused");
      if (explicit_prepared) std::printf("[OPENSUBDIV_S02_ASSETS] result=REUSE\n");
      return evaluator.release();
    }
  }

  /* Keep the established ASAN-safe stencil deletion contract. */

  // Generate stencil table to update the bi-cubic patches control vertices
  // after they have been re-posed (both for vertex & varying interpolation).
  //
  // Vertex stencils.
  StencilTableFactory::Options vertex_stencil_options;
  vertex_stencil_options.generateOffsets = stencil_generate_offsets;
  vertex_stencil_options.generateIntermediateLevels = stencil_generate_intermediate_levels;
  using StencilOwner = PreparedStencilOwnerS02;
  StencilOwner vertex_owner(StencilTableFactory::Create(*refiner, vertex_stencil_options));
  if (!vertex_owner) {
    return nullptr;
  }
  const StencilTable *vertex_stencils = vertex_owner.get();
  eval_trace.mark("vertex_stencils");
  // Varying stencils.
  //
  // TODO(sergey): Seems currently varying stencils are always required in
  // OpenSubdiv itself.
  StencilOwner varying_owner;
  const StencilTable *varying_stencils = nullptr;
  if (has_varying_data) {
    StencilTableFactory::Options varying_stencil_options;
    varying_stencil_options.generateOffsets = stencil_generate_offsets;
    varying_stencil_options.generateIntermediateLevels = stencil_generate_intermediate_levels;
    varying_stencil_options.interpolationMode = StencilTableFactory::INTERPOLATE_VARYING;
    varying_owner.reset(StencilTableFactory::Create(*refiner, varying_stencil_options));
    varying_stencils = varying_owner.get();
    if (!varying_stencils) {
      return nullptr;
    }
  }
  eval_trace.mark("varying_stencils");
  // Face warying stencil.
  std::vector<StencilOwner> face_varying_owners;
  face_varying_owners.reserve(num_face_varying_channels);
  std::vector<const StencilTable *> all_face_varying_stencils;
  all_face_varying_stencils.reserve(num_face_varying_channels);
  for (int face_varying_channel = 0; face_varying_channel < num_face_varying_channels;
       ++face_varying_channel)
  {
    StencilTableFactory::Options face_varying_stencil_options;
    face_varying_stencil_options.generateOffsets = stencil_generate_offsets;
    face_varying_stencil_options.generateIntermediateLevels = stencil_generate_intermediate_levels;
    face_varying_stencil_options.interpolationMode = StencilTableFactory::INTERPOLATE_FACE_VARYING;
    face_varying_stencil_options.fvarChannel = face_varying_channel;
    StencilOwner owner(StencilTableFactory::Create(*refiner, face_varying_stencil_options));
    if (!owner) {
      return nullptr;
    }
    all_face_varying_stencils.push_back(owner.get());
    face_varying_owners.push_back(std::move(owner));
  }
  eval_trace.mark("face_varying_stencils");
  // Generate bi-cubic patch table for the limit surface.
  PatchTableFactory::Options patch_options(level);
  patch_options.SetEndCapType(PatchTableFactory::Options::ENDCAP_GREGORY_BASIS);
  patch_options.useInfSharpPatch = use_inf_sharp_patch;
  patch_options.generateFVarTables = has_face_varying_data;
  patch_options.generateFVarLegacyLinearPatches = false;
  /* If PatchTableFactory throws, all completed stencil tables are owned
   * locally and released during unwinding. */
  const bool memory_profile = std::getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE") != nullptr;
  if (memory_profile) {
    /* Emit BEFORE the allocation implicated in the native crash. */
    std::fprintf(stderr,
                 "[OPENSUBDIV_PATCH_INPUT] levels=%d base_vertices=%d base_faces=%d total_vertices=%d\n",
                 refiner->GetNumLevels(), refiner->GetLevel(0).GetNumVertices(),
                 refiner->GetLevel(0).GetNumFaces(), refiner->GetNumVerticesTotal());
    std::fflush(stderr);
  }
  std::unique_ptr<const PatchTable> patch_owner(PatchTableFactory::Create(*refiner, patch_options));
  const PatchTable *patch_table = patch_owner.get();
  if (!patch_table) {
    return nullptr;
  }
  eval_trace.mark("patch_table");
  if (memory_profile) {
    int64_t patch_count = 0, patch_indices = 0;
    for (int a = 0; a < patch_table->GetNumPatchArrays(); ++a) {
      const int count = patch_table->GetNumPatches(a);
      patch_count += count;
      if (count > 0) {
        patch_indices += int64_t(count) * patch_table->GetPatchVertices(a, 0).size();
      }
    }
    std::fprintf(stderr,
                 "[OPENSUBDIV_PATCH_OUTPUT] patches=%lld control_indices=%lld local_points=%d\n",
                 static_cast<long long>(patch_count), static_cast<long long>(patch_indices),
                 patch_table->GetNumLocalPoints());
  }
  // Append local points stencils.
  // Point stencils.
  const StencilTable *local_point_stencil_table = patch_table->GetLocalPointStencilTable();
  if (local_point_stencil_table != nullptr) {
    const StencilTable *table = StencilTableFactory::AppendLocalPointStencilTable(
        *refiner, vertex_stencils, local_point_stencil_table);
    if (table == nullptr) {
      return nullptr;
    }
    vertex_owner.reset(table);
    vertex_stencils = vertex_owner.get();
  }
  // Varying stencils.
  if (has_varying_data) {
    const StencilTable *local_point_varying_stencil_table =
        patch_table->GetLocalPointVaryingStencilTable();
    if (local_point_varying_stencil_table != nullptr) {
      const StencilTable *table = StencilTableFactory::AppendLocalPointStencilTable(
          *refiner, varying_stencils, local_point_varying_stencil_table);
      if (!table) {
        return nullptr;
      }
      varying_owner.reset(table);
      varying_stencils = varying_owner.get();
    }
  }
  for (int face_varying_channel = 0; face_varying_channel < num_face_varying_channels;
       ++face_varying_channel)
  {
    const StencilTable *table = StencilTableFactory::AppendLocalPointStencilTableFaceVarying(
        *refiner,
        all_face_varying_stencils[face_varying_channel],
        patch_table->GetLocalPointFaceVaryingStencilTable(face_varying_channel),
        face_varying_channel);
    if (table != nullptr) {
      face_varying_owners[face_varying_channel].reset(table);
      all_face_varying_stencils[face_varying_channel] = table;
    }
  }
  eval_trace.mark("append_local_stencils");
  auto eval_output = make_backend_s02(vertex_stencils, varying_stencils,
                                      all_face_varying_stencils, patch_table,
                                      evaluator_type, evaluator_cache_descr);

  eval_trace.mark("backend_buffers");
  auto patch_map = std::make_unique<blender::opensubdiv::PatchMap>(*patch_table);
  eval_trace.mark("patch_map");
  /* Allocate the shared owner before binding the wrapper, while all
   * factory results are still protected by their local RAII owners. */
  std::shared_ptr<PreparedEvaluatorAssetsS02> prepared;
  if (use_prepared && can_retain_far_stencils_s02(
                          vertex_stencils, varying_stencils, all_face_varying_stencils)) {
    try {
      prepared = std::make_shared<PreparedEvaluatorAssetsS02>();
    }
    catch (const std::bad_alloc &) {
      /* Optional owner allocation must not discard the completed evaluator. */
    }
  }
  auto evaluator = std::make_unique<OpenSubdiv_Evaluator>();
  evaluator->type = evaluator_type;
  evaluator->eval_output = new blender::opensubdiv::EvalOutputAPI(eval_output.get(), patch_map.get());
  /* Transfer ownership only after the wrapper allocation has succeeded. */
  eval_output.release();
  if (prepared) {
    prepared->refiner = refiner;
    prepared->level = level;
    prepared->adaptive = is_adaptive;
    prepared->refined_levels = refiner->GetNumLevels();
    prepared->vertex = std::move(vertex_owner);
    prepared->varying = std::move(varying_owner);
    prepared->face_varying = std::move(face_varying_owners);
    prepared->face_varying_views = std::move(all_face_varying_stencils);
    prepared->patches = std::move(patch_owner);
    prepared->map = std::move(patch_map);
    evaluator->prepared_assets = prepared;
    evaluator->patch_map = prepared->map.get();
    evaluator->patch_table = prepared->patches.get();
    topology_refiner->prepared_cpu_assets = prepared;
    if (explicit_prepared) std::printf("[OPENSUBDIV_S02_ASSETS] result=CREATE\n");
  }
  else {
    evaluator->patch_map = patch_map.release();
    evaluator->patch_table = patch_owner.release();
    if (explicit_prepared && use_prepared) {
      std::printf("[OPENSUBDIV_S02_ASSETS] result=BUDGET_FALLBACK\n");
    }
  }
  eval_trace.mark("wrap_and_cleanup");
  return evaluator.release();
}
