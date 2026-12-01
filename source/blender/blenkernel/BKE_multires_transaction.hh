/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <cstddef>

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
