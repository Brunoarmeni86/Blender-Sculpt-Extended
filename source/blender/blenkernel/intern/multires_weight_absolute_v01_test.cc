/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "testing/testing.h"
#include "BKE_gtest_base.hh"
#include "multires_weight_absolute_v01.hh"

namespace blender::bke::multires_layers::absolute_v01::tests {
class AbsoluteKernelTest : public BlenderGTestBase {};
static Binding binding()
{
  return {1, 2, 3, 4, 5, 2};
}
constexpr int64_t budget = 65536;

TEST_F(AbsoluteKernelTest, signed_weights_and_no_recursive_drift)
{
  const float3 p(1.0f, 2.0f, 3.0f), d(0.25f, -0.5f, 1.0f);
  float3 out;
  for (int i = 0; i < 10000; ++i) {
    const float w = float(i % 17 - 8) * 0.125f;
    ASSERT_TRUE(compose_sample(p, d, 1.0f, w, out));
    for (int axis = 0; axis < 3; ++axis) {
      EXPECT_EQ(out[axis], float(double(p[axis]) + double(d[axis]) * (double(w) - 1.0)));
    }
  }
  ASSERT_TRUE(compose_sample(p, d, 1.0f, 1.0f, out));
  EXPECT_EQ(out, p);
}

TEST_F(AbsoluteKernelTest, nonfinite_and_overflow_leave_output)
{
  const float3 p(1.0f), d(2.0f), sentinel(7.0f);
  float3 out = sentinel;
  EXPECT_FALSE(compose_sample(p, d, 0.0f, std::numeric_limits<float>::quiet_NaN(), out));
  EXPECT_FALSE(compose_sample(p, float3(std::numeric_limits<float>::infinity()), 0.0f, 1.0f, out));
  EXPECT_FALSE(compose_sample(p, float3(std::numeric_limits<float>::max()), 0.0f, 2.0f, out));
  EXPECT_EQ(out, sentinel);
}

TEST_F(AbsoluteKernelTest, capture_and_binding)
{
  const Array<float3> surface(6, float3(2.0f));
  const Array<int> grids = {2, 0};
  const Array<int> canonical = {0, 2};
  Reference ref;
  ASSERT_TRUE(capture(surface.as_span(), grids.as_span(), 2, 1.0f, binding(), budget, ref));
  ASSERT_TRUE(reusable(ref, binding(), canonical.as_span(), 2));
  EXPECT_FALSE(reusable(ref, binding(), grids.as_span(), 2));
  EXPECT_FALSE(reusable(ref, binding(), canonical.as_span(), 1));
  for (int i = 0; i < 6; ++i) {
    Binding b = binding();
    switch (i) {
      case 0: ++b.view_generation; break;
      case 1: ++b.composition_epoch; break;
      case 2: ++b.surface_epoch; break;
      case 3: ++b.payload_epoch; break;
      case 4: ++b.layer_uid; break;
      case 5: ++b.level; break;
    }
    EXPECT_FALSE(reusable(ref, b, canonical.as_span(), 2));
  }
  const Array<int> duplicate = {0, 0};
  const Array<int> outside = {3};
  EXPECT_FALSE(capture(surface.as_span(), duplicate.as_span(), 2, 1.0f, binding(), budget, ref));
  EXPECT_FALSE(capture(surface.as_span(), outside.as_span(), 2, 1.0f, binding(), budget, ref));
  EXPECT_FALSE(capture(surface.as_span(), grids.as_span(), 2, 1.0f, binding(), 1, ref));
  EXPECT_TRUE(reusable(ref, binding(), canonical.as_span(), 2));
  EXPECT_EQ(ref.positions[0], float3(2.0f));
}

TEST_F(AbsoluteKernelTest, regional_seams_and_atomic_failure)
{
  const Array<float3> surface(6, float3(2.0f));
  const Array<int> grids = {0, 1, 2};
  const Array<int> payload = {0, 2};
  Array<float3> deltas(4, float3(0.5f));
  Reference ref;
  ASSERT_TRUE(capture(surface.as_span(), grids.as_span(), 2, 1.0f, binding(), budget, ref));
  Array<float3> out;
  ASSERT_TRUE(compose_region(ref, payload.as_span(), deltas.as_span(), -1.0f, budget, out));
  ASSERT_EQ(out.size(), 6);
  for (int i = 0; i < 6; ++i) {
    EXPECT_EQ(out[i], float3(i / 2 == 1 ? 2.0f : 1.0f));
  }
  deltas[3] = float3(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FALSE(compose_region(ref, payload.as_span(), deltas.as_span(), 2.0f, budget, out));
  EXPECT_FALSE(compose_region(ref, payload.as_span(), deltas.as_span(), 2.0f, 1, out));
  ASSERT_EQ(out.size(), 6);
  for (int i = 0; i < 6; ++i) {
    EXPECT_EQ(out[i], float3(i / 2 == 1 ? 2.0f : 1.0f));
    EXPECT_EQ(ref.positions[i], float3(2.0f));
  }
}

TEST_F(AbsoluteKernelTest, combined_budget)
{
  EXPECT_TRUE(transaction_fits(budget, 100, 100, 3, 2));
  EXPECT_FALSE(transaction_fits(budget, budget, 0, 3, 2));
  EXPECT_FALSE(transaction_fits(budget, -1, 0, 3, 2));
  EXPECT_FALSE(transaction_fits(budget, 0, budget, 3, 2));
  EXPECT_FALSE(transaction_fits(budget, 0, 0, std::numeric_limits<int64_t>::max(), 2));
}

TEST_F(AbsoluteKernelTest, sparse_parallel_against_serial)
{
  constexpr int count = 4096, area = 25;
  constexpr int64_t large_budget = 16 * 1024 * 1024;
  Array<float3> surface(count * area);
  Array<int> grids(count), payload(count / 4);
  Array<float3> deltas(payload.size() * area);
  for (int i = 0; i < count; ++i) {
    grids[i] = i;
  }
  for (int64_t i = 0; i < surface.size(); ++i) {
    surface[i] = float3(float(i % 97) * 0.03125f, float(i % 13), -0.125f);
  }
  for (int64_t i = 0; i < payload.size(); ++i) {
    payload[i] = int(i * 4 + 1);
  }
  for (int64_t i = 0; i < deltas.size(); ++i) {
    deltas[i] = float3(float(i % 19) * 0.015625f, -0.25f, 0.5f);
  }
  Reference ref;
  ASSERT_TRUE(capture(surface.as_span(), grids.as_span(), area, 0.375f, binding(), large_budget, ref));
  for (const float w : {-1.25f, 0.0f, 0.375f, 2.0f}) {
    Array<float3> out;
    ASSERT_TRUE(compose_region(ref, payload.as_span(), deltas.as_span(), w, large_budget, out));
    ASSERT_EQ(out.size(), surface.size());
    for (int g = 0; g < count; ++g) {
      for (int j = 0; j < area; ++j) {
        const int offset = g * area + j;
        float3 expected = surface[offset];
        if (g % 4 == 1) {
          const float3 &d = deltas[(g / 4) * area + j];
          for (int axis = 0; axis < 3; ++axis) {
            expected[axis] = float(double(expected[axis]) + double(d[axis]) *
                                   (double(w) - 0.375));
          }
        }
        ASSERT_EQ(out[offset], expected);
      }
    }
  }
}

TEST_F(AbsoluteKernelTest, malformed_inputs_rejected)
{
  const Array<float3> surface(6, float3(1.0f));
  const Array<int> grids = {0, 2};
  const Array<int> missing = {1};
  const Array<int> duplicate = {0, 0};
  const Array<int> reversed = {2, 0};
  const Array<int> negative = {-1};
  const Array<float3> deltas(4, float3(0.25f));
  Reference ref;
  ASSERT_TRUE(capture(surface.as_span(), grids.as_span(), 2, 0.0f, binding(), budget, ref));
  Array<float3> out(1, float3(99.0f));
  EXPECT_FALSE(compose_region(ref, missing.as_span(), deltas.as_span().slice(0, 2), 1.0f, budget, out));
  EXPECT_FALSE(compose_region(ref, duplicate.as_span(), deltas.as_span(), 1.0f, budget, out));
  EXPECT_FALSE(compose_region(ref, reversed.as_span(), deltas.as_span(), 1.0f, budget, out));
  EXPECT_FALSE(compose_region(ref, grids.as_span(), deltas.as_span().slice(0, 3), 1.0f, budget, out));
  EXPECT_FALSE(capture(surface.as_span(), negative.as_span(), 2, 0.0f, binding(), budget, ref));
  EXPECT_FALSE(capture(surface.as_span(), grids.as_span(), 0, 0.0f, binding(), budget, ref));
  Binding invalid = binding();
  invalid.payload_epoch = 0;
  EXPECT_FALSE(capture(surface.as_span(), grids.as_span(), 2, 0.0f, invalid, budget, ref));
  EXPECT_FALSE(reusable(ref, invalid, grids.as_span(), 2));
  ASSERT_EQ(out.size(), 1);
  EXPECT_EQ(out[0], float3(99.0f));
  EXPECT_TRUE(reusable(ref, binding(), grids.as_span(), 2));
}

TEST_F(AbsoluteKernelTest, mixed_magnitude_precision)
{
  const float3 p(1.0e8f, 1.0e-12f, -123.456f);
  const float3 d(0.125f, -1.0e-13f, 123.456f);
  float3 out;
  for (const float w : {-100.0f, -0.001f, 0.0f, 0.75f, 1.0f, 100.0f}) {
    ASSERT_TRUE(compose_sample(p, d, 0.75f, w, out));
    for (int axis = 0; axis < 3; ++axis) {
      EXPECT_EQ(out[axis], float(double(p[axis]) + double(d[axis]) * (double(w) - 0.75)));
    }
  }
  ASSERT_TRUE(compose_sample(p, d, 0.75f, 0.75f, out));
  EXPECT_EQ(out, p);
}

}  // namespace blender::bke::multires_layers::absolute_v01::tests
