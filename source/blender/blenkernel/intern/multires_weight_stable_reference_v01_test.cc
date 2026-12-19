/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_weight_stable_reference_v01.hh"
#include "testing/testing.h"

namespace blender::bke::multires_layers::stable_reference_v01::tests {

static StableBinding initial()
{
  StableBinding s;
  s.observed = {1, 1, 1, 1, 42, 3};
  s.storage_epoch = 1;
  s.transaction_serial = 1;
  s.effective_weight = 1.0f;
  return s;
}

static TransitionReceipt scalar(const StableBinding &s)
{
  TransitionReceipt r;
  r.before = s;
  r.after = s;
  ++r.after.transaction_serial;
  ++r.after.observed.composition_epoch;
  r.after.observed.surface_epoch += 3;
  ++r.after.observed.payload_epoch;
  r.after.effective_weight = -0.75f;
  r.kind = TransitionKind::Strength;
  r.exclusive_scalar_verified = true;
  r.native_completed = true;
  r.lifetime_verified = true;
  r.footprint_verified = true;
  return r;
}

TEST(MultiresStableReferenceV01, RepeatedScalarTransitions)
{
  auto s = initial();
  for (int i = 0; i < 10000; ++i) {
    auto r = scalar(s);
    r.after.effective_weight = i % 2 ? 1.0f : -0.75f;
    ASSERT_TRUE(advance(s, r));
    EXPECT_TRUE(s.matches(r.after));
  }
  EXPECT_EQ(s.transaction_serial, 10001u);
}

TEST(MultiresStableReferenceV01, MissingProofRevokes)
{
  for (int i = 0; i < 4; ++i) {
    auto s = initial();
    auto r = scalar(s);
    bool *proofs[] = {&r.exclusive_scalar_verified, &r.native_completed,
                      &r.lifetime_verified, &r.footprint_verified};
    *proofs[i] = false;
    EXPECT_FALSE(advance(s, r));
    EXPECT_FALSE(s.valid());
  }
}

TEST(MultiresStableReferenceV01, IdentityChangesRejected)
{
  for (int i = 0; i < 4; ++i) {
    auto s = initial();
    auto r = scalar(s);
    switch (i) {
      case 0: ++r.after.storage_epoch; break;
      case 1: ++r.after.observed.view_generation; break;
      case 2: ++r.after.observed.layer_uid; break;
      case 3: ++r.after.observed.level; break;
    }
    EXPECT_FALSE(advance(s, r));
    EXPECT_FALSE(s.valid());
  }
}

TEST(MultiresStableReferenceV01, ReplayAndSerialOverflow)
{
  auto s = initial();
  const auto r = scalar(s);
  ASSERT_TRUE(advance(s, r));
  EXPECT_FALSE(advance(s, r));
  EXPECT_FALSE(s.valid());
  s = initial();
  s.transaction_serial = std::numeric_limits<uint64_t>::max();
  EXPECT_FALSE(advance(s, scalar(s)));
}

TEST(MultiresStableReferenceV01, InvalidEpochAndWeight)
{
  for (int i = 0; i < 5; ++i) {
    auto s = initial();
    auto r = scalar(s);
    switch (i) {
      case 0: r.after.observed.surface_epoch = 0; break;
      case 1: r.after.observed.composition_epoch = 0; break;
      case 2: r.after.observed.payload_epoch = 0; break;
      case 3: r.after.effective_weight = std::numeric_limits<float>::infinity(); break;
      case 4: r.after.observed.surface_epoch = s.observed.surface_epoch; break;
    }
    EXPECT_FALSE(advance(s, r));
  }
}

TEST(MultiresStableReferenceV01, VisibilityAndNoGeometryChange)
{
  auto s = initial();
  auto r = scalar(s);
  r.kind = TransitionKind::Visibility;
  r.after.effective_weight = 0.0f;
  ASSERT_TRUE(advance(s, r));
  r = scalar(s);
  r.after.effective_weight = s.effective_weight;
  r.after.observed.surface_epoch = s.observed.surface_epoch;
  EXPECT_TRUE(advance(s, r));
  r = scalar(s);
  r.kind = TransitionKind::Unknown;
  EXPECT_FALSE(advance(s, r));
}

}  // namespace blender::bke::multires_layers::stable_reference_v01::tests
