/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace blender::bke::multires_changes {

/* Runtime notification contract, not serialized DNA. A channel describes
 * which payload was invalidated, not how values are stored or interpolated.
 * A notification can conservatively cover more than the actual write. */
enum class Channel : uint8_t { Positions, Colors, Masks, FaceSets, Visibility, Topology, Count };
inline constexpr size_t channel_count = size_t(Channel::Count);
using ChannelMask = uint32_t;
inline constexpr ChannelMask all_channels = (ChannelMask(1) << channel_count) - 1;
inline constexpr bool valid_channel(Channel c)
{
  return size_t(c) < channel_count;
}
inline constexpr ChannelMask bit(Channel c)
{
  return valid_channel(c) ? ChannelMask(1) << size_t(c) : 0;
}
inline constexpr bool valid_mask(ChannelMask m)
{
  return (m & ~all_channels) == 0;
}

/* A topology notification invalidates all derived channel views. Otherwise
 * the payload revisions stay independent. Geometry->normals and
 * Mask/Visibility->selection dependencies belong to each consumer's mask. */
inline constexpr ChannelMask dependency_closure(ChannelMask changed)
{
  return (changed & bit(Channel::Topology)) ? all_channels : changed;
}
enum class Footprint : uint8_t { None, Subset, Full };
inline constexpr Footprint footprint(bool dirty, size_t subset_size)
{
  return subset_size ? Footprint::Subset : dirty ? Footprint::Full : Footprint::None;
}

struct Revisions {
  std::array<uint64_t, channel_count> channel{};
  bool exhausted = false;

  /* Serialized owner/tag calls only, same contract as the native PBVH journal.
   * Saturation permanently disables revision-based acceptance; never wrap. */
  constexpr bool notify(ChannelMask changed)
  {
    if (!valid_mask(changed) || exhausted) { return false; }
    changed = dependency_closure(changed);
    for (size_t i=0; i<channel_count; ++i) {
      if ((changed & (ChannelMask(1)<<i)) &&
          channel[i] == std::numeric_limits<uint64_t>::max()) {
        exhausted = true;
        return false;
      }
    }
    for (size_t i=0; i<channel_count; ++i) {
      if (changed & (ChannelMask(1)<<i)) { ++channel[i]; }
    }
    return true;
  }
  constexpr bool matches(const Revisions &other, ChannelMask dependencies) const
  {
    if (exhausted || other.exhausted || !dependencies || !valid_mask(dependencies)) {
      return false;
    }
    /* Every view depends on the ordered topology. Owner identity and coverage
     * of external mutations must be proven independently before cache reuse. */
    dependencies |= bit(Channel::Topology);
    for (size_t i=0; i<channel_count; ++i) {
      if ((dependencies & (ChannelMask(1)<<i)) && channel[i]!=other.channel[i]) {
        return false;
      }
    }
    return true;
  }
};

static_assert(footprint(true,0)==Footprint::Full);
static_assert(footprint(false,1)==Footprint::Subset);
static_assert(footprint(false,0)==Footprint::None);
}  // namespace blender::bke::multires_changes
