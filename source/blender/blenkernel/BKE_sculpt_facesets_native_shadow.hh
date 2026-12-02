/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_owner_registry.hh"
#include "BKE_multires_transaction.hh"
#include "BKE_sculpt_facesets_shared_edit.hh"
#include "BKE_sculpt_facesets_quad_edit_v18.hh"

namespace blender::bke::facesets_native_shadow {
namespace fs = facesets_shared;
namespace quad = facesets_quad_v18;
namespace tx = multires_transaction;
using multires_changes::Channel;
using multires_changes::bit;

/* Diagnostic-only local bridge: actual legacy uniform import and live
 * selected cells, but no original-owner, global orientation or complete
 * retained protection proof. A private epoch belongs to this temporary
 * cell model only. No publish API, no native write, no cache authorization.
 * The positive corner token may be a scope-local index if a legacy
 * binding is absent; it is never evidence of persistent corner identity.
 * Do not substitute for QuadShadow's full validity contract. */
inline fs::Result stage(const quad::QuadGrid &imported, int corner_id, int live_side,
                        const std::vector<quad::QuadFootprint> &cells,
                        int target, size_t budget, fs::Transaction &out)
{
  if (corner_id <= 0 || target <= 0 || !imported.ids.empty() || imported.uniform_id <= 0 ||
      !quad::supported_side(imported.side) || !quad::supported_side(live_side) ||
      live_side > imported.side) {
    return fs::Result::Invalid;
  }
  const int width = live_side - 1;
  std::vector<fs::Command> commands(size_t(width)*width);
  for (const auto &cell : cells) {
    if (cell.span != 1 || cell.x < 0 || cell.y < 0 ||
        cell.x >= width || cell.y >= width) {
      return fs::Result::Invalid;
    }
    commands[size_t(cell.y)*width+cell.x] = {0,target};
  }
  const std::vector<fs::Grid> source{{1,imported.side,imported.uniform_id,{}}};
  const std::vector<int> binding{corner_id};
  const std::vector<fs::Request> requests{
      {0,live_side,commands.data(),int(commands.size()),nullptr,0,fs::Protection::Skip}};
  const uint64_t epoch = multires_owner::allocate_epoch();
  if (!epoch) { return fs::Result::Invalid; }
  multires_changes::Revisions local_revisions;
  tx::ChannelPlan plan(budget,epoch,local_revisions,bit(Channel::FaceSets),
                       bit(Channel::FaceSets));
  fs::Transaction pending;
  const auto result = fs::stage_transaction(source,binding,1,requests,budget,pending);
  if (result != fs::Result::Staged) { return result; }
  for (const auto &delta : pending.deltas) {
    const int count = quad::dense_storage_count(1,delta.replacement.side);
    if (count <= 0 || !plan.reserve(Channel::FaceSets,size_t(count),sizeof(int))) {
      return fs::Result::OverBudget;
    }
  }
  if (!plan.prepared(Channel::FaceSets,true) || !plan.seal(epoch,local_revisions,true)) {
    return fs::Result::Invalid;
  }
  out = std::move(pending);
  return fs::Result::Staged;
}
}  // namespace blender::bke::facesets_native_shadow
