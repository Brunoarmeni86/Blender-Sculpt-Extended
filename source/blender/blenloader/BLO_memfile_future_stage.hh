/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstddef>
#include <vector>

namespace blender::blo {

/* Stage predecessor metadata, without modifying an existing undo snapshot.
 * Caller owns the predecessor chunks and serializes access throughout encode.
 * The stage stores one pointer per matching chunk, not copies of chunk bytes.
 * Abandoning a failed encode leaves the predecessor unchanged.
 */
template<typename Chunk> class MemFileFutureStage {
  std::vector<Chunk *> matches_;

 public:
  void match(Chunk &chunk) { matches_.push_back(&chunk); }
  std::size_t match_count() const { return matches_.size(); }

  template<typename Range> void finalize(Range &previous, bool success)
  {
    if (success) {
      for (Chunk &chunk : previous) {
        chunk.is_identical_future = false;
      }
      for (Chunk *chunk : matches_) {
        chunk->is_identical_future = true;
      }
    }
    matches_.clear();
  }
};

}  // namespace blender::blo
