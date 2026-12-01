/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstddef>
#include <vector>
#include <algorithm>

namespace blender::bke::multires_transaction {

/* Non-owning staging contract. Owners allocate and validate all payloads
 * before seal(); publication must consist exclusively of no-fail exchanges.
 * This object does not itself provide rollback or synchronization. */
/* Shared preflight for acquired attribute spans; zero-sized spans are valid. */
constexpr bool writer_valid(const bool acquired, const bool domain_matches,
                            const std::size_t actual, const std::size_t expected)
{
  return acquired && domain_matches && actual == expected;
}

enum class State { Preparing, Ready, Published, Aborted };

class Plan {
  std::size_t budget_;
  std::size_t bytes_ = 0;
  State state_ = State::Preparing;

 public:
  explicit constexpr Plan(const std::size_t budget) : budget_(budget) {}
  constexpr State state() const { return state_; }
  constexpr std::size_t bytes() const { return bytes_; }
  constexpr bool reserve(const std::size_t count, const std::size_t element_size)
  {
    if (state_ != State::Preparing) { return false; }
    if (!element_size || count > (budget_ - bytes_) / element_size) {
      state_ = State::Aborted;
      return false;
    }
    bytes_ += count * element_size;
    return true;
  }
  constexpr bool seal(const bool validated)
  {
    if (state_ != State::Preparing) { return false; }
    state_ = validated ? State::Ready : State::Aborted;
    return validated;
  }
  constexpr bool abort()
  {
    if (state_ == State::Published) { return false; }
    state_ = State::Aborted;
    return true;
  }
  /* Called only after the owner has completed no-fail publication. */
  constexpr bool mark_published()
  {
    if (state_ != State::Ready) { return false; }
    state_ = State::Published;
    return true;
  }
};

/* Sparse capture/dirty index set. Callers must bind indices to the current
 * topology and supply the correct dependency adjacency before publication. */
class SparseRegions {
  std::size_t extent_;
  std::vector<std::size_t> indices_;

 public:
  explicit SparseRegions(std::size_t extent) : extent_(extent) {}
  bool add(std::size_t index)
  {
    if (index >= extent_) {
      return false;
    }
    const auto it = std::lower_bound(indices_.begin(), indices_.end(), index);
    if (it == indices_.end() || *it != index) {
      indices_.insert(it, index);
    }
    return true;
  }
  const std::vector<std::size_t> &indices() const { return indices_; }
  bool reserve_payload(Plan &plan, std::size_t bytes_per_grid) const
  {
    return plan.reserve(indices_.size(), bytes_per_grid);
  }
  /* One-ring expansion uses the original seed set, never newly added entries.
   * Invalid adjacency leaves the set unchanged. */
  template<typename Neighbors> bool expand_one_ring(Neighbors neighbors)
  {
    std::vector<std::size_t> staged = indices_;
    for (const auto index : indices_) {
      for (const auto neighbor : neighbors(index)) {
        if (static_cast<std::size_t>(neighbor) >= extent_) {
          return false;
        }
        staged.push_back(static_cast<std::size_t>(neighbor));
      }
    }
    std::sort(staged.begin(), staged.end());
    staged.erase(std::unique(staged.begin(), staged.end()), staged.end());
    indices_.swap(staged);
    return true;
  }
};

namespace contract {
constexpr bool budget()
{
  Plan p(16);
  return p.reserve(3, 4) && !p.reserve(2, 4) &&
         p.bytes() == 12 && p.state() == State::Aborted && !p.seal(true);
}
constexpr bool lifecycle()
{
  Plan p(16);
  return p.reserve(4, 4) && p.seal(true) && !p.reserve(1, 1) &&
         p.mark_published() && !p.abort() && !p.mark_published();
}
static_assert(budget());
static_assert(lifecycle());
}  // namespace contract
}  // namespace blender::bke::multires_transaction
