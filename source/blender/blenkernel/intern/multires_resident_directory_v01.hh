/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <cstring>
#include <type_traits>
#include <vector>

#include "multires_shared_page_v00.hh"

namespace blender::bke::multires_layers {

/* Isolated M05-V01 directory. A copy owns an independent directory and pins
 * resident float3 payloads. Null entries consume no payload allocation.
 * The native owner must serialize acquisition, edit and publication; this
 * class is not a depsgraph barrier, evaluator lease or DNA representation. */
class ResidentDisplacementDirectory {
 public:
  enum class WriteMode { Partial, FullOverwrite, Clear };
  enum class WriteResult { Success, InvalidRequest, AllocationFailure };

  struct GridWrite {
    size_t grid;
    WriteMode mode;
  };

  struct WritableGrid {
    size_t grid;
    float (*data)[3];
    int64_t size;
  };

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

  /* Exchange both owners without copying payloads or changing grid metadata.
   * Directories must have matching page extents; caller owns both write scopes. */
  bool exchange_page(const size_t grid,
                     ResidentDisplacementDirectory &other,
                     const size_t other_grid) noexcept
  {
    if (grid >= pages_.size() || other_grid >= other.pages_.size() ||
        samples_per_page_ != other.samples_per_page_) {
      return false;
    }
    pages_[grid].swap(other.pages_[other_grid]);
    return true;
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
    if (grid >= pages_.size() || !SharedDisplacementPage::valid_size(samples_per_page_)) {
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
      std::memmove(dst.exclusive_mutable(), source, bytes);
      return true;
    }
    auto replacement = SharedDisplacementPage::copy_of(source, samples_per_page_);
    if (!replacement.data()) {
      return false;
    }
    dst = std::move(replacement);
    return true;
  }

  /* M05-V02: prepare once per grid, then run a native-style kernel on the
   * writable payloads. Sorted unique requests describe the actual write set,
   * not a post-write dirty journal. A caller must hold the exclusive owner
   * boundary until the callback has returned, including all worker joins.
   *
   * Partial: retain existing samples, or start with zero on an absent page.
   * FullOverwrite: the callback must initialize EVERY sample, with no reads
   * of the previous contents. Clear: no callback entry and no allocation.
   * Unchanged grids must be omitted. All fallible preparation happens before
   * publishing any page. The kernel is infallible and must not retain pointers,
   * reenter the directory, allocate fallibly, or acquire new owners.
   *
   * Allocate receives read-only old data for partial clones only; mode and
   * source specify the preparation contract. It must not reenter the directory
   * and must produce an independent correctly initialized page. */
  template<typename Allocate, typename Kernel>
  WriteResult write_region(const std::vector<GridWrite> &requests,
                           Allocate allocate,
                           Kernel kernel)
  {
    static_assert(std::is_nothrow_invocable_v<Kernel &, const std::vector<WritableGrid> &>,
                  "M05 publication requires an infallible synchronous kernel");
    if (!SharedDisplacementPage::valid_size(samples_per_page_)) {
      return WriteResult::InvalidRequest;
    }
    size_t writable_count = 0;
    for (size_t i = 0; i < requests.size(); ++i) {
      const auto &request = requests[i];
      if (request.grid >= pages_.size() || (i && requests[i - 1].grid >= request.grid) ||
          (request.mode != WriteMode::Partial && request.mode != WriteMode::FullOverwrite &&
           request.mode != WriteMode::Clear)) {
        return WriteResult::InvalidRequest;
      }
      writable_count += request.mode != WriteMode::Clear;
    }

    struct Staged {
      size_t grid;
      SharedDisplacementPage page;
    };
    std::vector<Staged> staged;
    std::vector<WritableGrid> writable;
    if (writable_count > writable.max_size()) {
      return WriteResult::AllocationFailure;
    }
    try {
      writable.reserve(writable_count);
      for (const auto &request : requests) {
        const auto &page = pages_[request.grid];
        if (request.mode == WriteMode::Clear) {
          continue;
        }
        if (!page.is_exclusive()) {
          const auto *old = request.mode == WriteMode::Partial ? page.data() : nullptr;
          auto candidate = allocate(old, samples_per_page_, request.mode);
          if (!candidate.data() || candidate.size() != samples_per_page_ ||
              !candidate.is_exclusive()) {
            return WriteResult::AllocationFailure;
          }
          staged.push_back({request.grid, std::move(candidate)});
        }
        writable.push_back({request.grid, nullptr, samples_per_page_});
      }
    }
    catch (const std::bad_alloc &) {
      return WriteResult::AllocationFailure;
    }

    /* No further allocations. No observer may acquire this directory during
     * publication or execution. Existing immutable owners retain their pages. */
    for (auto &entry : staged) {
      pages_[entry.grid].swap(entry.page);
      entry.page = {};
    }
    size_t write_i = 0;
    for (const auto &request : requests) {
      if (request.mode == WriteMode::Clear) {
        pages_[request.grid] = {};
        continue;
      }
      auto *ptr = pages_[request.grid].exclusive_mutable();
      BLI_assert(ptr);
      writable[write_i++].data = ptr;
    }
    kernel(std::as_const(writable));
    return WriteResult::Success;
  }

  template<typename Kernel>
  WriteResult write_region(const std::vector<GridWrite> &requests, Kernel kernel)
  {
    return write_region(
        requests,
        [](const float (*old)[3], const int64_t size, const WriteMode mode) {
          if (mode == WriteMode::FullOverwrite) {
            return SharedDisplacementPage::uninitialized_for_overwrite(size);
          }
          return old ? SharedDisplacementPage::copy_of(old, size) :
                       SharedDisplacementPage::zeroed(size);
        },
        std::move(kernel));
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
    if (!SharedDisplacementPage::valid_size(samples_per_page_)) {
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
            writable = page.exclusive_mutable();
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
