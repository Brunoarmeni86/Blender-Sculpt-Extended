/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <cstring>
#include <utility>
#include "testing/testing.h"
#include "multires_shared_page_v00.hh"

namespace blender::bke::multires_layers::tests {

TEST(MultiresSharedPageV00, Sparse)
{
  SharedDisplacementPage a;
  auto b = a;
  EXPECT_EQ(a.data(), nullptr);
  EXPECT_EQ(b.ensure_mutable(), nullptr);
  EXPECT_EQ(b.size(), 0);
}

TEST(MultiresSharedPageV00, ExclusiveAndDetach)
{
  auto a = SharedDisplacementPage::zeroed(8);
  ASSERT_NE(a.data(), nullptr);
  auto *p = a.ensure_mutable();
  EXPECT_EQ(p, a.data());
  p[0][0] = -0.0f;
  p[7][2] = 3.25f;
  auto b = a;
  EXPECT_EQ(a.data(), b.data());
  auto *q = b.ensure_mutable();
  ASSERT_NE(q, a.data());
  EXPECT_EQ(std::memcmp(q, a.data(), 8 * sizeof(float[3])), 0);
  q[7][2] = 9.0f;
  EXPECT_EQ(a.data()[7][2], 3.25f);
  EXPECT_EQ(b.data()[7][2], 9.0f);
}

TEST(MultiresSharedPageV00, TransferAndRetirement)
{
  auto a = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(a.data(), nullptr);
  a.ensure_mutable()[1][1] = 2.0f;
  const auto *p = a.data();
  auto b = std::move(a);
  EXPECT_EQ(a.data(), nullptr);
  EXPECT_EQ(a.size(), 0);
  EXPECT_EQ(b.data(), p);
  {
    auto c = b;
    b = SharedDisplacementPage{};
    EXPECT_EQ(c.data(), p);
    EXPECT_EQ(c.data()[1][1], 2.0f);
    EXPECT_EQ(c.ensure_mutable(), p);
    b = c;
  }
  EXPECT_EQ(b.data(), p);
  EXPECT_EQ(b.ensure_mutable(), p);
}

TEST(MultiresSharedPageV00, ReplaceAndSelfAssignment)
{
  auto a = SharedDisplacementPage::zeroed(2);
  ASSERT_NE(a.data(), nullptr);
  auto b = a;
  const auto *p = b.data();
  a = a;
  EXPECT_EQ(a.data(), p);
  a = SharedDisplacementPage::zeroed(3);
  ASSERT_NE(a.data(), nullptr);
  EXPECT_NE(a.data(), p);
  EXPECT_EQ(a.size(), 3);
  EXPECT_EQ(b.size(), 2);
  EXPECT_EQ(b.data(), p);
}

}  // namespace blender::bke::multires_layers::tests
