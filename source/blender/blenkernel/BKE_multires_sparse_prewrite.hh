/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#include "BKE_multires_journal_observation.hh"

/* T153.9A: standalone shadow storage. All methods require caller serialization
 * and a quiescent live layout; capture plus the subsequent write must be one
 * lease. No native authority, no self-certification of untouched grids.
 * A missing writer cannot be detected by this container alone. */
namespace blender::bke::multires_journal {
enum class PrewriteState { Idle, Armed, Invalid };
enum class PrewriteFailure { None, Scope, Layout, Budget, Allocation, UnknownWriter, Nonfinite };
enum class PrewriteResult { Captured, AlreadyCaptured, Refused };

/* AUDIT04: a PBVH subset test and two agreeing journals are not independent
 * proof. Until an active-layer-specific proof is implemented, the native
 * caller supplies false. Legacy control is explicitly diagnostic only. */
enum class LayerLocalRoute { Full, Verified, LegacyControl };
inline LayerLocalRoute layer_local_route(bool local_enabled,
                                         bool independent_layer_proof,
                                         bool legacy_control)
{
  if (!local_enabled) {
    return LayerLocalRoute::Full;
  }
  if (independent_layer_proof) {
    return LayerLocalRoute::Verified;
  }
  return legacy_control ? LayerLocalRoute::LegacyControl : LayerLocalRoute::Full;
}
using PrewritePosition = std::array<float, 3>;
static_assert(sizeof(PrewritePosition) == 3 * sizeof(float));

inline bool sparse_prewrite_shadow_enabled()
{
  static const bool enabled = []() {
    const char *v = std::getenv("BLENDER_MULTIRES_SPARSE_PREWRITE_SHADOW_T1539");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

/* PERF02-B2: request only independent shadow capture, never publication
 * authority. The native caller excludes dense baseline mode and requires a
 * successful retained-view boundary. Existing writers use the same leases. */
inline bool sparse_prewrite_independent_requested()
{
  static const bool enabled = []() {
    const char *v = std::getenv("BLENDER_MULTIRES_SPARSE_INDEPENDENT_PERF02");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled && sparse_prewrite_shadow_enabled();
}

struct PrewriteDelta {
  bool valid = false;
  uint64_t captured_grids = 0, changed_grids = 0, changed_samples = 0;
  uint64_t nonfinite = 0, bytes = 0;
};

class SparsePrewrite {
  Scope scope_{};
  PrewriteState state_ = PrewriteState::Idle;
  PrewriteFailure failure_ = PrewriteFailure::None;
  /* Lazily allocated blocks: no table proportional to total grid count.
   * Directory is sorted by block ID; capture order stays independent. All
   * accesses retain the existing caller metadata serialization contract. */
  static constexpr int block_size = 64;
  using Slots = std::array<std::unique_ptr<PrewritePosition[]>, block_size>;
  struct Block {
    int id;
    std::unique_ptr<Slots> slots;
  };
  std::vector<Block> blocks_;
  std::vector<int> captured_;

  auto find_block(int id)
  {
    return std::lower_bound(blocks_.begin(),blocks_.end(),id,
                            [](const Block &b,int i){return b.id<i;});
  }
  auto find_block(int id) const
  {
    return std::lower_bound(blocks_.begin(),blocks_.end(),id,
                            [](const Block &b,int i){return b.id<i;});
  }

  /* Requested vector capacity growth plus old allocation is included in
   * admission. Allocator bookkeeping/rounding is not logical metadata. */
  template<typename T> bool ensure_capacity(std::vector<T> &v)
  {
    if (v.size()<v.capacity()) return true;
    const size_t limit=metadata_budget/sizeof(T);
    if (v.capacity()>=limit) return false;
    const size_t next=std::min(limit,std::max(size_t(1),v.capacity()*2));
    if (next*sizeof(T)>metadata_budget-metadata_bytes()) return false;
    v.reserve(next);
    return metadata_bytes()<=metadata_budget;
  }
  uint64_t count_ = 0, bytes_ = 0, budget_ = 0;

  void invalidate(PrewriteFailure why)
  {
    if (state_ != PrewriteState::Invalid) {
      failure_ = why;
    }
    state_ = PrewriteState::Invalid;
  }

 public:
  static constexpr uint64_t default_budget = uint64_t(64) * 1024 * 1024;
  static constexpr uint64_t metadata_budget = uint64_t(16) * 1024 * 1024;
  const Scope &scope() const { return scope_; }
  PrewriteState state() const { return state_; }
  PrewriteFailure failure() const { return failure_; }
  uint64_t captured_count() const { return count_; }
  uint64_t payload_bytes() const { return bytes_; }
  uint64_t metadata_bytes() const
  {
    return uint64_t(blocks_.capacity())*sizeof(Block) +
           uint64_t(blocks_.size())*sizeof(Slots) +
           uint64_t(captured_.capacity())*sizeof(int);
  }
  int captured_grid(uint64_t i) const { return i < count_ ? captured_[i] : -1; }
  const PrewritePosition *original(int grid) const
  {
    if (grid<0 || grid>=scope_.grids) return nullptr;
    const auto it=find_block(grid/block_size);
    return it!=blocks_.end() && it->id==grid/block_size ?
               (*it->slots)[grid%block_size].get() : nullptr;
  }

  /* Only call after a successful publication or independent clean binding.
   * Do not use a dirty flag alone as evidence. Partial/failed publication
   * must leave this object (including its original bytes) intact. */
  bool arm_clean(const Scope &scope, uint64_t budget = default_budget)
  {
    if (state_ != PrewriteState::Idle || !scope.valid() ||
        (scope_.valid() && scope.publication <= scope_.publication)) {
      invalidate(PrewriteFailure::Scope);
      return false;
    }
    if (!budget || budget > default_budget ||
        uint64_t(scope.area) > std::numeric_limits<size_t>::max() / sizeof(PrewritePosition)) {
      invalidate(PrewriteFailure::Budget);
      return false;
    }
    scope_ = scope;
    budget_ = budget;
    state_ = PrewriteState::Armed;
    failure_ = PrewriteFailure::None;
    return true;
  }

  void unknown_before_write() { invalidate(PrewriteFailure::UnknownWriter); }

  /* live must refer to the full contiguous grid before the first write.
   * A refusal cannot authorize a sparse write, but the caller may proceed
   * on its conservative path AFTER invalidation. Already captured grids
   * always retain the very first original bytes. */
  template<typename Position>
  PrewriteResult capture_before(const Scope &scope, int grid,
                                const Position *live, uint64_t samples)
  {
    if (state_ != PrewriteState::Armed) {
      return PrewriteResult::Refused;
    }
    if (!(scope == scope_)) {
      invalidate(PrewriteFailure::Scope);
      return PrewriteResult::Refused;
    }
    if (!live || grid < 0 || grid >= scope_.grids || samples != uint64_t(scope_.area)) {
      invalidate(PrewriteFailure::Layout);
      return PrewriteResult::Refused;
    }
    if (original(grid)) {
      return PrewriteResult::AlreadyCaptured;
    }
    const uint64_t bytes = samples * sizeof(PrewritePosition);
    if (bytes > budget_ - bytes_) {
      invalidate(PrewriteFailure::Budget);
      return PrewriteResult::Refused;
    }
    for (uint64_t i = 0; i < samples; ++i) {
      for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(live[i][a])) {
          invalidate(PrewriteFailure::Nonfinite);
          return PrewriteResult::Refused;
        }
      }
    }
    std::unique_ptr<PrewritePosition[]> p(new (std::nothrow) PrewritePosition[samples]);
    if (!p) {
      invalidate(PrewriteFailure::Allocation);
      return PrewriteResult::Refused;
    }
    for (uint64_t i = 0; i < samples; ++i) {
      for (int a = 0; a < 3; ++a) {
        const float component = live[i][a];
        std::memcpy(&p[i][a], &component, sizeof(float));
      }
    }
    try {
      if (!ensure_capacity(captured_)) {
        invalidate(PrewriteFailure::Budget);
        return PrewriteResult::Refused;
      }
      const int id=grid/block_size;
      auto it=find_block(id);
      if (it==blocks_.end() || it->id!=id) {
        if (!ensure_capacity(blocks_) ||
            metadata_bytes()>metadata_budget-sizeof(Slots)) {
          invalidate(PrewriteFailure::Budget);
          return PrewriteResult::Refused;
        }
        auto slots=std::make_unique<Slots>();
        it=blocks_.insert(find_block(id),Block{id,std::move(slots)});
      }
      (*it->slots)[grid%block_size]=std::move(p);
      captured_.push_back(grid);
    }
    catch (...) {
      invalidate(PrewriteFailure::Allocation);
      return PrewriteResult::Refused;
    }
    ++count_;
    bytes_ += bytes;
    return PrewriteResult::Captured;
  }

  /* Observer is called once per actual changed sample in captured grids.
   * No claim about grids not captured. Invalid or nonfinite data refuses
   * proof even if some changes were already reported to the observer. */
  template<typename ReadGrid, typename Observer>
  PrewriteDelta compare_captured(const Scope &scope, const ReadGrid &read,
                                 const Observer &observe)
  {
    PrewriteDelta out;
    out.captured_grids = count_;
    out.bytes = bytes_;
    if (state_ != PrewriteState::Armed || !(scope == scope_)) {
      if (!(scope == scope_)) {
        invalidate(PrewriteFailure::Scope);
      }
      return out;
    }
    for (uint64_t j = 0; j < count_; ++j) {
      const int g = captured_[j];
      const auto *now = read(g);
      const auto *before = original(g);
      if (!now) {
        invalidate(PrewriteFailure::Layout);
        return out;
      }
      bool grid_changed = false;
      for (int k = 0; k < scope_.area; ++k) {
        bool finite = true;
        for (int a = 0; a < 3; ++a) {
          finite &= std::isfinite(now[k][a]);
        }
        out.nonfinite += !finite;
        bool changed = false;
        for (int a = 0; a < 3; ++a) {
          const float component = now[k][a];
          changed |= std::memcmp(&before[k][a], &component, sizeof(float)) != 0;
        }
        if (changed) {
          grid_changed = true;
          ++out.changed_samples;
          observe(g, k);
        }
      }
      out.changed_grids += grid_changed;
    }
    if (out.nonfinite) {
      invalidate(PrewriteFailure::Nonfinite);
    }
    else {
      out.valid = true;
    }
    return out;
  }

  /* This boundary is supplied by the native publication protocol, NOT
   * inferred from compare_captured(). A failed publish must not call it. */
  void retire_after_verified_boundary()
  {
    std::vector<Block>().swap(blocks_);
    std::vector<int>().swap(captured_);
    count_ = bytes_ = budget_ = 0;
    state_ = PrewriteState::Idle;
    failure_ = PrewriteFailure::None;
    /* Retain previous scope to reject reused publication epochs. */
  }
};
}  // namespace blender::bke::multires_journal
