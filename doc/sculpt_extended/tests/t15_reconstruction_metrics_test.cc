/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_reconstruction_audit.hh"
#include <array>
#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_reconstruction_audit;
using Point = std::array<float, 3>;

int main()
{
  const Point zero{0, 0, 0};
  {
    const Point one{1, 0, 0}, two{2, 0, 0};
    assert(protected_repair_slot_valid(zero, zero, one, zero, true));
    assert(!protected_repair_slot_valid(zero, one, one, zero, true));
    assert(!protected_repair_slot_valid(zero, zero, one, one, true));
    assert(protected_repair_slot_valid(zero, one, two, two, false));
    assert(!protected_repair_slot_valid(zero, one, two, one, false));
    assert(!protected_repair_slot_valid(zero, zero, zero, Point{-0.0f,0,0}, true));
  }
  {
    using R = ResidualProgress;
    const Point one{1,0,0}, two{2,0,0}, minus_one{-1,0,0};
    assert(residual_progress(zero,two,one,true) == R::Improved);
    assert(residual_progress(zero,one,zero,true) == R::Improved);
    assert(residual_progress(zero,one,one,true) == R::Same);
    assert(residual_progress(zero,one,minus_one,true) == R::Rejected);
    assert(residual_progress(zero,one,two,true) == R::Rejected);
    assert(residual_progress(zero,two,one,false) == R::Rejected);
    assert(residual_progress(zero,zero,Point{-0.0f,0,0},true) == R::Rejected);
    assert(residual_progress(zero,Point{-0.0f,0,0},zero,true) == R::Improved);
    assert(residual_progress(zero,one,Point{NAN,0,0},true) == R::Rejected);
  }
  {
    using T = ProtectionTransition;
    assert(protection_transition(false, false, false, true) == T::Unchanged);
    assert(protection_transition(true, true, false, true) == T::BeforePublication);
    assert(protection_transition(false, true, true, true) == T::PublicationOnly);
    assert(protection_transition(true, false, true, true) == T::Restored);
    assert(protection_transition(true, true, true, true) == T::AllDistinct);
    assert(protection_transition(false, false, true, true) == T::Invalid);
    assert(protection_transition(false, true, false, true) == T::Invalid);
    assert(protection_transition(true, false, false, true) == T::Invalid);
    assert(protection_transition(false, false, false, false) == T::Invalid);
  }
  {
    Metrics m;
    assert(!m.comparable() && std::isnan(m.rms()));
    m.add(zero, zero);
    assert(m.comparable() && m.samples == 1 && m.bit_changed == 0 && m.maximum() == 0);
  }
  {
    Metrics m;
    m.add(zero, Point{3, 4, 0});
    m.add(zero, zero);
    assert(m.maximum() == 5 && std::abs(m.rms() - std::sqrt(12.5)) < 1e-12);
  }
  {
    Metrics m;
    m.add(zero, Point{-0.0f, 0, 0});
    assert(m.bit_changed == 1 && m.rms() == 0);
  }
  {
    Metrics m;
    m.add(zero, Point{std::numeric_limits<float>::infinity(), 0, 0});
    assert(m.nonfinite == 1 && !m.comparable() && std::isnan(m.maximum()));
  }
  {
    Metrics m;
    m.add(Point{std::numeric_limits<float>::quiet_NaN(), 0, 0}, zero);
    assert(m.nonfinite == 1 && !m.comparable());
  }
  {
    Partition p;
    p.get(true, false).add(zero, Point{1, 0, 0});
    p.get(true, true).add(zero, Point{2, 0, 0});
    p.get(false, false).add(zero, Point{3, 0, 0});
    p.get(false, true).add(zero, Point{4, 0, 0});
    assert(p.selected_interior.maximum() == 1);
    assert(p.selected_boundary.maximum() == 2);
    assert(p.excluded_interior.maximum() == 3);
    assert(p.excluded_boundary.maximum() == 4);
  }
  {
    Metrics m;
    const float large = std::numeric_limits<float>::max();
    m.add(Point{-large, 0, 0}, Point{large, 0, 0});
    assert(m.comparable() && std::isfinite(m.maximum()) && m.maximum() > double(large));
  }
  {
    SeamAudit audit;
    const SeamMember members[] = {{0, true, zero, zero},
                                  {1, false, Point{3, 4, 0}, zero}};
    assert(audit.observe(members, 2));
    assert(audit.groups == 1 && audit.mixed_groups == 1);
    assert(audit.mixed_pairs.raw.maximum() == 5 && audit.mixed_pairs.live.maximum() == 0);
    assert(audit.selected_pairs.raw.samples == 0 && audit.excluded_pairs.raw.samples == 0);
  }
  {
    SeamAudit audit;
    const SeamMember members[] = {{1, true, zero, zero},
                                  {2, true, Point{1, 0, 0}, zero},
                                  {3, false, Point{5, 0, 0}, zero},
                                  {4, false, Point{6, 0, 0}, zero}};
    assert(audit.observe(members, 4));
    assert(audit.selected_pairs.raw.samples == 1 && audit.excluded_pairs.raw.samples == 1);
    assert(audit.mixed_pairs.raw.samples == 4 && audit.mixed_pairs.raw.maximum() == 6);
  }
  {
    SeamAudit audit;
    const SeamMember members[] = {{0, true, zero, zero}, {0, false, zero, zero}};
    assert(!audit.observe(members, 2) && audit.rejected_groups == 1);
    assert(audit.groups == 0 && audit.mixed_pairs.raw.samples == 0);
  }
  {
    SeamAudit audit;
    const SeamMember single{};
    assert(!audit.observe(&single, 1));
    assert(!audit.observe(&single, SeamAudit::max_members + 1));
    assert(!audit.observe(nullptr, 2));
    assert(audit.groups == 0 && audit.rejected_groups == 3);
  }
  {
    SeamAudit audit;
    const SeamMember members[] = {
        {1, false, zero, zero},
        {2, false, Point{std::numeric_limits<float>::quiet_NaN(), 0, 0}, zero}};
    assert(audit.observe(members, 2));
    assert(audit.excluded_pairs.raw.nonfinite == 1);
    assert(!audit.excluded_pairs.raw.comparable() && audit.excluded_pairs.live.comparable());
  }
  {
    SeamAudit audit;
    std::array<SeamMember, SeamAudit::max_members> members{};
    for (int i = 0; i < SeamAudit::max_members; ++i) {
      members[i].slot = uint64_t(i);
      members[i].selected = true;
      members[i].raw = Point{float(i), 0, 0};
    }
    assert(audit.observe(members.data(), SeamAudit::max_members));
    assert(audit.selected_pairs.raw.samples == 2016);
    assert(audit.selected_pairs.raw.maximum() == 63);
  }
  {
    assert(rebuild_payload_fits(25958400, 507000, 12));
    assert(rebuild_payload_fits(25958400, uint64_t(1323) * 4225, 12));
    assert(!rebuild_payload_fits(102236544, 507000, 12));
  }
  {
    assert(rebuild_payload_fits(10, 5, 12, 480));
    assert(!rebuild_payload_fits(10, 5, 12, 479));
    assert(!rebuild_payload_fits(10, 11, 12, 1000));
  }
  {
    const auto huge = std::numeric_limits<uint64_t>::max();
    assert(!rebuild_payload_fits(huge, 1, 12, huge));
    assert(!rebuild_payload_fits(1, 1, huge, huge));
    assert(!rebuild_payload_fits(0, 0, 12));
    assert(!rebuild_payload_fits(1, 0, 12));
    assert(!rebuild_payload_fits(1, 1, 0));
  }
  std::puts("T15_RECONSTRUCTION_METRICS_REFERENCE_PASS cases=16");
}
