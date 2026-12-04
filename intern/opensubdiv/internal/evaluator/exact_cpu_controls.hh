/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cstddef>

namespace blender::opensubdiv {
inline bool exact_cpu_controls_enabled()
{
  const char *v = std::getenv("BLENDER_OSD_INCREMENTAL_CPU");
  return v && v[0] == '1' && v[1] == '\0';
}

inline void exact_cpu_trace(const char *mode)
{
  const char *trace = std::getenv("BLENDER_SHAPEKEY_LOCAL_TRACE");
  if (trace && trace[0] == '1') {
    std::printf("[OSD_EXACT_CPU] upload=%s\n", mode);
  }
}

/* The CPU buffer itself owns the authoritative coarse bytes. Never compare
 * uninitialized storage, and never cache a borrowed Mesh/Key pointer.
 * All updates enter here; a raw buffer escape invalidates the witness. */
class ExactCpuControls {
  int initialized_prefix_ = 0;
  bool complete_ = false;
  bool refined_ = false;
  bool escaped_ = false;

 public:
  void invalidate() { initialized_prefix_ = 0; complete_ = refined_ = false; }
  /* A returned mutable raw pointer may remain live after a subsequent full
   * upload. One invalidation cannot re-establish exclusivity. */
  void expose() { invalidate(); escaped_ = true; }
  bool can_skip_refine() const { return !escaped_ && complete_ && refined_; }
  void mark_refined(bool success) { refined_ = !escaped_ && complete_ && success; }

  template<typename Read, typename Write>
  void update(const float *src, int start, int count, int total, int width, Read read, Write write)
  {
    if (escaped_) {
      write(src, start, count);
      return;
    }
    if (start < 0 || count < 0 || total < 0 || width <= 0 ||
        start > total || count > total - start) {
      invalidate();
      write(src, start, count); /* preserve existing API contract */
      return;
    }
    if (!count) {
      return;
    }
    const size_t stride = size_t(width);
    if (complete_) {
      const float *current = read() + size_t(start) * stride;
      if (std::memcmp(src, current, size_t(count) * stride * sizeof(float)) == 0) {
        exact_cpu_trace("SKIP");
        return;
      }
      /* Bound fragmented transfers. A full update is cheaper for dense changes. */
      int runs = 0;
      bool in_run = false;
      for (int i = 0; i < count; ++i) {
        const bool changed = std::memcmp(src + size_t(i) * stride,
                                        current + size_t(i) * stride,
                                        stride * sizeof(float)) != 0;
        if (changed && !in_run) ++runs;
        in_run = changed;
        if (runs > 32) break;
      }
      if (runs <= 32) {
        exact_cpu_trace("RUNS");
        int i = 0;
        while (i < count) {
          if (std::memcmp(src + size_t(i) * stride, current + size_t(i) * stride,
                          stride * sizeof(float)) == 0) { ++i; continue; }
          const int first = i++;
          while (i < count &&
                 std::memcmp(src + size_t(i) * stride, current + size_t(i) * stride,
                             stride * sizeof(float)) != 0) ++i;
          write(src + size_t(first) * stride, start + first, i - first);
        }
      }
      else {
        write(src, start, count);
      }
    }
    else {
      write(src, start, count);
      if (start <= initialized_prefix_ && start + count > initialized_prefix_) {
        initialized_prefix_ = start + count;
      }
      complete_ = initialized_prefix_ == total;
    }
    refined_ = false;
  }
};
}  // namespace blender::opensubdiv
