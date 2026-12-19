/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "multires_weight_stable_owner_v01.hh"
#include "multires_weight_stable_runtime_v01.hh"
#include "multires_weight_stable_storage_v01.hh"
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


TEST(MultiresStableReferenceV01, OwnerDetachedAndRestored)
{
  StableOwner owner;
  Array<float3> surface(2, float3(1.0f, 2.0f, 3.0f));
  Array<float3> delta(1, float3(2.0f, 0.0f, 0.0f));
  const int footprint[] = {0, 1};
  const int payload[] = {0};
  auto s = initial();
  constexpr int64_t budget = 65536;
  ASSERT_TRUE(owner.initialize(surface.as_span(), Span<int>(footprint, 2), Span<int>(payload, 1),
                               delta.as_span(), 1, s, budget, 0));
  surface[0] = float3(99.0f);
  delta[0] = float3(99.0f);
  for (int i = 0; i < 10000; ++i) {
    auto r = scalar(s);
    r.after.effective_weight = i % 2 ? 1.0f : -0.75f;
    Array<float3> output;
    ASSERT_TRUE(owner.compose(s, r.after.effective_weight, budget, 0, output));
    ASSERT_EQ(output.size(), 2);
    EXPECT_EQ(output[0].x, i % 2 ? 1.0f : -2.5f);
    EXPECT_EQ(output[1].x, 1.0f);
    ASSERT_TRUE(owner.accept(r));
    s = r.after;
  }
  EXPECT_TRUE(owner.valid());
  owner.clear();
  EXPECT_FALSE(owner.valid());
  EXPECT_EQ(owner.charge(), 0);
}

TEST(MultiresStableReferenceV01, OwnerBudgetAndRevocation)
{
  StableOwner owner;
  const float3 surface[] = {float3(1.0f)};
  const float3 delta[] = {float3(2.0f)};
  const int grids[] = {0};
  const auto s = initial();
  constexpr int64_t budget = 65536;
  EXPECT_FALSE(owner.initialize(Span<float3>(surface, 1), Span<int>(grids, 1), Span<int>(grids, 1), Span<float3>(delta, 1), 1, s, 1, 0));
  EXPECT_EQ(owner.charge(), 0);
  ASSERT_TRUE(owner.initialize(Span<float3>(surface, 1), Span<int>(grids, 1), Span<int>(grids, 1), Span<float3>(delta, 1), 1, s, budget, 0));
  EXPECT_FALSE(owner.initialize(Span<float3>(surface, 1), Span<int>(grids, 1), Span<int>(grids, 1), Span<float3>(delta, 1), 1, s, budget, 0));
  Array<float3> output;
  EXPECT_FALSE(owner.compose(s, 0.0f, owner.charge(), 0, output));
  EXPECT_TRUE(output.is_empty());
  auto stale = s;
  ++stale.storage_epoch;
  EXPECT_FALSE(owner.compose(stale, 0.0f, budget, 0, output));
  auto r = scalar(s);
  r.lifetime_verified = false;
  EXPECT_FALSE(owner.accept(r));
  EXPECT_FALSE(owner.valid());
  EXPECT_EQ(owner.charge(), 0);
}

TEST(MultiresStableReferenceV01, OwnerRejectsMalformedPayload)
{
  StableOwner owner;
  const float3 surface[] = {float3(1.0f), float3(2.0f)};
  const float3 delta[] = {float3(2.0f)};
  const int footprint[] = {0};
  const int outside[] = {1};
  const int inside[] = {0};
  const float3 bad[] = {float3(std::numeric_limits<float>::infinity())};
  const auto s = initial();
  EXPECT_FALSE(owner.initialize(Span<float3>(surface, 2), Span<int>(footprint, 1), Span<int>(outside, 1), Span<float3>(delta, 1), 1, s, 65536, 0));
  EXPECT_FALSE(owner.initialize(Span<float3>(surface, 2), Span<int>(footprint, 1), Span<int>(inside, 1), Span<float3>(bad, 1), 1, s, 65536, 0));
  EXPECT_FALSE(owner.valid());
  EXPECT_EQ(owner.charge(), 0);
}


static bool capture_runtime(ShadowRuntime &runtime, const StableBinding &s)
{
  const float3 surface[] = {float3(1.0f)};
  const float3 delta[] = {float3(2.0f, 0.0f, 0.0f)};
  const int grids[] = {0};
  return runtime.capture(Span<float3>(surface, 1), Span<int>(grids, 1),
                         Span<int>(grids, 1), Span<float3>(delta, 1),
                         1, s, 65536, 0);
}

TEST(MultiresStableReferenceV01, RuntimePrepareComplete)
{
  ShadowRuntime runtime;
  auto s = initial();
  ASSERT_TRUE(capture_runtime(runtime, s));
  for (int i = 0; i < 10000; ++i) {
    auto r = scalar(s);
    r.after.effective_weight = i % 2 ? 1.0f : -0.75f;
    Array<float3> output;
    ASSERT_TRUE(runtime.prepare(s, r.after.effective_weight, r.kind, 65536, 0, output));
    ASSERT_TRUE(runtime.has_pending());
    ASSERT_EQ(output.size(), 1);
    EXPECT_EQ(output[0].x, i % 2 ? 1.0f : -2.5f);
    ASSERT_TRUE(runtime.complete(r));
    EXPECT_FALSE(runtime.has_pending());
    s = r.after;
  }
}

TEST(MultiresStableReferenceV01, RuntimeRejectsInvalidCompletion)
{
  for (int i = 0; i < 4; ++i) {
    ShadowRuntime runtime;
    const auto s = initial();
    auto r = scalar(s);
    ASSERT_TRUE(capture_runtime(runtime, s));
    Array<float3> output;
    ASSERT_TRUE(runtime.prepare(s, r.after.effective_weight, r.kind, 65536, 0, output));
    switch (i) {
      case 0: r.native_completed = false; break;
      case 1: r.after.effective_weight = 0.0f; break;
      case 2: r.kind = TransitionKind::Visibility; break;
      case 3: ++r.before.storage_epoch; break;
    }
    EXPECT_FALSE(runtime.complete(r));
    EXPECT_FALSE(runtime.has_pending());
    EXPECT_EQ(runtime.retained_charge(), 0);
  }
}

TEST(MultiresStableReferenceV01, RuntimeAbortAndDuplicate)
{
  ShadowRuntime runtime;
  const auto s = initial();
  const auto r = scalar(s);
  ASSERT_TRUE(capture_runtime(runtime, s));
  Array<float3> output;
  ASSERT_TRUE(runtime.prepare(s, r.after.effective_weight, r.kind, 65536, 0, output));
  Array<float3> duplicate;
  EXPECT_FALSE(runtime.prepare(s, r.after.effective_weight, r.kind, 65536, 0, duplicate));
  EXPECT_TRUE(duplicate.is_empty());
  EXPECT_FALSE(runtime.complete(r));
  ASSERT_TRUE(capture_runtime(runtime, s));
  output = {};
  ASSERT_TRUE(runtime.prepare(s, r.after.effective_weight, r.kind, 65536, 0, output));
  runtime.abort();
  EXPECT_FALSE(runtime.complete(r));
  EXPECT_EQ(runtime.retained_charge(), 0);
}

TEST(MultiresStableReferenceV01, StorageRejectsForgedBefore)
{
  for (int i = 0; i < 2; ++i) {
    StorageIdentity storage;
    const auto s = initial();
    ASSERT_TRUE(storage.begin(s.observed, s.effective_weight, true));
    auto before = storage.snapshot(s.observed, s.effective_weight);
    ASSERT_TRUE(before.valid());
    if (i == 0) {
      ++before.observed.payload_epoch;
    }
    else {
      before.effective_weight = 0.5f;
    }
    EXPECT_FALSE(storage.snapshot(before.observed, before.effective_weight).valid());
    const auto r = scalar(before);
    TransitionReceipt receipt;
    EXPECT_FALSE(storage.complete(before, r.after.observed, r.after.effective_weight,
                                  r.kind, true, true, true, true, receipt));
    EXPECT_FALSE(storage.snapshot(s.observed, s.effective_weight).valid());
  }
}

TEST(MultiresStableReferenceV01, StorageAdvanceAndReplay)
{
  StorageIdentity storage;
  const auto s = initial();
  ASSERT_TRUE(storage.begin(s.observed, s.effective_weight, true));
  const auto before = storage.snapshot(s.observed, s.effective_weight);
  const auto r = scalar(before);
  TransitionReceipt receipt;
  ASSERT_TRUE(storage.complete(before, r.after.observed, r.after.effective_weight,
                               r.kind, true, true, true, true, receipt));
  EXPECT_TRUE(receipt.after.matches(r.after));
  EXPECT_TRUE(storage.snapshot(r.after.observed, r.after.effective_weight).matches(r.after));
  EXPECT_FALSE(storage.snapshot(s.observed, s.effective_weight).valid());
  EXPECT_FALSE(storage.complete(before, r.after.observed, r.after.effective_weight,
                                r.kind, true, true, true, true, receipt));
  ASSERT_TRUE(storage.begin(s.observed, s.effective_weight, true));
  EXPECT_NE(storage.snapshot(s.observed, s.effective_weight).storage_epoch, before.storage_epoch);
}

static bool capture_coordinator(TransactionCoordinator &tx, const StableBinding &s,
                                const bool verified = true)
{
  const float3 surface[] = {float3(1.0f)};
  const float3 delta[] = {float3(2.0f, 0.0f, 0.0f)};
  const int grids[] = {0};
  return tx.capture(s.observed, s.effective_weight, verified,
                    Span<float3>(surface, 1), Span<int>(grids, 1),
                    Span<int>(grids, 1), Span<float3>(delta, 1), 1, 65536, 0);
}

TEST(MultiresStableReferenceV01, CoordinatorRepeatedTransitions)
{
  TransactionCoordinator tx;
  auto s = initial();
  ASSERT_TRUE(capture_coordinator(tx, s));
  for (int i = 0; i < 10000; ++i) {
    auto r = scalar(s);
    r.after.effective_weight = i % 2 ? 1.0f : -0.75f;
    Array<float3> output;
    ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                           r.kind, 65536, 0, output));
    ASSERT_EQ(output.size(), 1);
    EXPECT_EQ(output[0].x, i % 2 ? 1.0f : -2.5f);
    ASSERT_TRUE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                            true, true, true, true));
    s = r.after;
  }
}

TEST(MultiresStableReferenceV01, CoordinatorAdmissionAndRevocation)
{
  TransactionCoordinator tx;
  const auto s = initial();
  const auto r = scalar(s);
  Array<float3> output;
  EXPECT_FALSE(capture_coordinator(tx, s, false));
  EXPECT_FALSE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                          r.kind, 65536, 0, output));
  ASSERT_TRUE(capture_coordinator(tx, s));
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  EXPECT_FALSE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                           true, true, false, true));
  output = {};
  EXPECT_FALSE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                          r.kind, 65536, 0, output));
  EXPECT_FALSE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                           true, true, true, true));
}

TEST(MultiresStableReferenceV01, CoordinatorDuplicateAndReplay)
{
  TransactionCoordinator tx;
  const auto s = initial();
  const auto r = scalar(s);
  ASSERT_TRUE(capture_coordinator(tx, s));
  Array<float3> output;
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  Array<float3> duplicate;
  EXPECT_FALSE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                          r.kind, 65536, 0, duplicate));
  EXPECT_FALSE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                           true, true, true, true));
  ASSERT_TRUE(capture_coordinator(tx, s));
  output = {};
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  ASSERT_TRUE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                          true, true, true, true));
  EXPECT_FALSE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                           true, true, true, true));
}


TEST(MultiresStableReferenceV01, ShadowRepeatedZeroAndVisibility)
{
  TransactionCoordinator tx;
  auto s = initial();
  ASSERT_TRUE(capture_coordinator(tx, s));
  const float weights[] = {1.5f, -0.75f, 0.0f, 1.0f};
  for (int i = 0; i < 10000; ++i) {
    auto r = scalar(s);
    r.after.effective_weight = weights[i % 4];
    r.kind = i % 4 >= 2 ? TransitionKind::Visibility : TransitionKind::Strength;
    Array<float3> output;
    ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                           r.kind, 65536, 0, output));
    ASSERT_EQ(output.size(), 1);
    EXPECT_EQ(output[0].x, 1.0f + 2.0f * (r.after.effective_weight - 1.0f));
    ASSERT_TRUE(tx.complete_shadow(r.after.observed, r.after.effective_weight, r.kind, true));
    s = r.after;
  }
}

TEST(MultiresStableReferenceV01, ShadowCannotPromote)
{
  TransactionCoordinator tx;
  auto s = initial();
  ASSERT_TRUE(capture_coordinator(tx, s));
  auto r = scalar(s);
  Array<float3> output;
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  ASSERT_TRUE(tx.complete_shadow(r.after.observed, r.after.effective_weight, r.kind, true));
  s = r.after;
  r = scalar(s);
  r.after.effective_weight = 1.0f;
  output = {};
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  EXPECT_FALSE(tx.complete(r.after.observed, r.after.effective_weight, r.kind,
                           true, true, true, true));
}

TEST(MultiresStableReferenceV01, ShadowCoverageBudgetAndEvidenceRefusal)
{
  TransactionCoordinator tx;
  const auto s = initial();
  const auto r = scalar(s);
  const int good[] = {0};
  const int bad[] = {1};
  ASSERT_TRUE(capture_coordinator(tx, s));
  ASSERT_TRUE(tx.verify_coverage(Span<int>(good, 1), Span<int>(good, 1)));
  EXPECT_FALSE(tx.verify_coverage(Span<int>(good, 1), Span<int>(bad, 1)));
  Array<float3> output;
  EXPECT_FALSE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                          r.kind, 65536, 0, output));
  ASSERT_TRUE(capture_coordinator(tx, s));
  EXPECT_FALSE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                          r.kind, 65536, 65536, output));
  EXPECT_TRUE(output.is_empty());
  ASSERT_TRUE(capture_coordinator(tx, s));
  ASSERT_TRUE(tx.prepare(s.observed, s.effective_weight, r.after.effective_weight,
                         r.kind, 65536, 0, output));
  EXPECT_FALSE(tx.complete_shadow(r.after.observed, r.after.effective_weight, r.kind, false));
  EXPECT_FALSE(tx.complete_shadow(r.after.observed, r.after.effective_weight, r.kind, true));
}

}  // namespace blender::bke::multires_layers::stable_reference_v01::tests
