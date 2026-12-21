/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <cstring>
#include <vector>

#include "multires_shared_page_v00.hh"

namespace blender::bke::multires_layers {

/* Isolated M05-V01 directory. A copy owns an independent directory and pins
 * resident float3 payloads. Null entries consume no payload allocation.
 * The native owner must serialize acquisition, edit and publication; this
 * class is not a depsgraph barrier, evaluator lease or DNA representation. */
class ResidentDisplacementDirectory {
 public:
  struct Edit {
    size_t grid;
    int64_t sample;
    float value[3];
  };

 private:
  std::vector<SharedDisplacementPage> pages_;
  int64_t samples_per_page_;

  static bool same_sample(const float *a, const float *b)
  {
    return std::memcmp(a, b, sizeof(float[3])) == 0;
  }

  bool changes(const SharedDisplacementPage &page, const Edit &edit) const
  {
    const float zero[3] = {};
    return !same_sample(page.data() ? page.data()[edit.sample] : zero, edit.value);
  }

 public:
  ResidentDisplacementDirectory(const size_t grids, const int64_t samples_per_page)
      : pages_(grids), samples_per_page_(samples_per_page)
  {
  }

  size_t grids() const
  {
    return pages_.size();
  }

  int64_t samples_per_page() const
  {
    return samples_per_page_;
  }

  void swap(ResidentDisplacementDirectory &other) noexcept
  {
    pages_.swap(other.pages_);
    std::swap(samples_per_page_, other.samples_per_page_);
  }

  const SharedDisplacementPage &page(const size_t grid) const
  {
    return pages_.at(grid);
  }

  /* Adoption is restricted to freshly owned typed allocations. It is not a
   * replacement for the existing MDisps allocator contract. */
  bool adopt(const size_t grid, float (*&data)[3])
  {
    return grid < pages_.size() && pages_[grid].adopt(data, samples_per_page_);
  }

  /* Full-page replacement never clones the old page. Explicit null clears a
   * page; an allocated all-zero or signed-zero page is not compacted. */
  bool replace(const size_t grid, const float (*source)[3])
  {
    if (grid >= pages_.size() || samples_per_page_ <= 0 ||
        uint64_t(samples_per_page_) > std::numeric_limits<size_t>::max() / sizeof(float[3])) {
      return false;
    }
    auto &dst = pages_[grid];
    if (!source) {
      dst = {};
      return true;
    }
    const size_t bytes = size_t(samples_per_page_) * sizeof(float[3]);
    if (dst.data() && std::memcmp(dst.data(), source, bytes) == 0) {
      return true;
    }
    if (dst.is_exclusive()) {
      std::memmove(dst.ensure_mutable(), source, bytes);
      return true;
    }
    auto replacement = SharedDisplacementPage::copy_of(source, samples_per_page_);
    if (!replacement.data()) {
      return false;
    }
    dst = std::move(replacement);
    return true;
  }

  /* Edits must be unique and sorted by (grid, sample). All required shared
   * detaches and sparse allocations are prepared before any mutation.
   * Allocation failure or invalid edits leave the directory unchanged.
   * No whole-directory scan, exclusive-page clone or per-sample atomic.
   * Allocate must return an independent, exact copy (or a zeroed sparse page).
   * The allocator overload also enables deterministic failure injection. */
  template<typename Allocate>
  bool apply(const std::vector<Edit> &edits, Allocate allocate)
  {
    if (samples_per_page_ <= 0) {
      return false;
    }
    for (size_t i = 0; i < edits.size(); ++i) {
      const auto &e = edits[i];
      if (e.grid >= pages_.size() || e.sample < 0 || e.sample >= samples_per_page_) {
        return false;
      }
      if (i && (edits[i - 1].grid > e.grid ||
                (edits[i - 1].grid == e.grid && edits[i - 1].sample >= e.sample))) {
        return false;
      }
    }

    struct Staged {
      size_t grid;
      SharedDisplacementPage page;
    };
    std::vector<Staged> staged;
    for (size_t i = 0; i < edits.size();) {
      const size_t grid = edits[i].grid;
      const auto &page = pages_[grid];
      bool changed = false;
      do {
        changed |= changes(page, edits[i]);
        ++i;
      } while (i < edits.size() && edits[i].grid == grid);
      if (changed && !page.is_exclusive()) {
        auto candidate = allocate(page.data(), samples_per_page_);
        if (!candidate.data() || candidate.size() != samples_per_page_ ||
            !candidate.is_exclusive()) {
          return false;
        }
        staged.push_back({grid, std::move(candidate)});
      }
    }
    /* No further allocations: all changed pages are now exclusive. */
    for (auto &entry : staged) {
      pages_[entry.grid].swap(entry.page);
      entry.page = {};  /* Retire the old owner immediately. */
    }
    for (size_t i = 0; i < edits.size();) {
      const size_t grid = edits[i].grid;
      auto &page = pages_[grid];
      float (*writable)[3] = nullptr;
      do {
        const auto &edit = edits[i++];
        if (changes(page, edit)) {
          if (!writable) {
            writable = page.ensure_mutable();
            BLI_assert(writable != nullptr);
          }
          std::memcpy(writable[edit.sample], edit.value, sizeof(float[3]));
        }
      } while (i < edits.size() && edits[i].grid == grid);
    }
    return true;
  }

  bool apply(const std::vector<Edit> &edits)
  {
    return apply(edits, [](const float (*data)[3], const int64_t size) {
      return data ? SharedDisplacementPage::copy_of(data, size) :
                    SharedDisplacementPage::zeroed(size);
    });
  }
};

/* Independently owned read descriptor for high pages. Strength, visibility,
 * level and logical UID are captured by value, not through a borrowed layer
 * pointer. Native bindings still need cage, hidden and correction lifetimes. */
struct ResidentLayerSnapshot {
  const int uid;
  const int level;
  const int flags;
  const float strength;
  const ResidentDisplacementDirectory high;
};

}  // namespace blender::bke::multires_layers
