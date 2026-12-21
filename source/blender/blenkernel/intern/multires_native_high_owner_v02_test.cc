/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "testing/testing.h"
#include "multires_native_high_owner_v02.hh"

namespace blender::bke::multires_layers::tests {

namespace high = resident_high;

TEST(MultiresNativeHighOwnerV02, AdoptShareDetachRelease)
{
  unsigned int master_hidden = 3, reader_hidden = 7;
  MDisps master{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 native test"), &master_hidden};
  MDisps reader{4, 2, nullptr, &reader_hidden};
  ASSERT_NE(master.disps, nullptr);
  master.disps[1][2] = 5;
  auto *original = master.disps;
  SharedDisplacementPage a, b;
  ASSERT_TRUE(high::adopt_exclusive(master, a));
  ASSERT_TRUE(high::share_into(master, a, reader, b));
  EXPECT_EQ(reader.disps, original);
  auto *write = high::ensure_mutable(master, a);
  ASSERT_NE(write, nullptr);
  EXPECT_NE(write, original);
  write[1][2] = 9;
  EXPECT_EQ(master.disps, write);
  EXPECT_EQ(reader.disps[1][2], 5);
  EXPECT_EQ(master.hidden, &master_hidden);
  EXPECT_EQ(reader.hidden, &reader_hidden);
  ASSERT_TRUE(high::release(master, a));
  EXPECT_EQ(master.disps, nullptr);
  EXPECT_EQ(reader.disps, original);
  ASSERT_TRUE(high::release(reader, b));
  EXPECT_EQ(reader.disps, nullptr);
  EXPECT_EQ(reader.totdisp, 4);
  EXPECT_EQ(reader.level, 2);
}

TEST(MultiresNativeHighOwnerV02, RejectUnmanagedOrMismatched)
{
  MDisps unmanaged{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 native unmanaged"), nullptr};
  MDisps empty{4, 2, nullptr, nullptr};
  ASSERT_NE(unmanaged.disps, nullptr);
  const auto *original = unmanaged.disps;
  SharedDisplacementPage a, b;
  EXPECT_FALSE(high::share_into(unmanaged, a, empty, b));
  EXPECT_FALSE(high::release(unmanaged, a));
  EXPECT_EQ(high::ensure_mutable(unmanaged, a), nullptr);
  EXPECT_EQ(unmanaged.disps, original);
  ASSERT_TRUE(high::adopt_exclusive(unmanaged, a));
  MDisps wrong{3, 2, nullptr, nullptr};
  EXPECT_FALSE(high::share_into(unmanaged, a, wrong, b));
  EXPECT_FALSE(high::exchange(unmanaged, a, wrong, b));
  auto wrong_page = SharedDisplacementPage::zeroed(3);
  EXPECT_FALSE(high::replace_prepared(unmanaged, a, std::move(wrong_page)));
  EXPECT_NE(wrong_page.data(), nullptr);
  ASSERT_TRUE(high::release(unmanaged, a));
}

TEST(MultiresNativeHighOwnerV02, ExchangeAndPreparedReplacement)
{
  unsigned int hidden_a = 1, hidden_b = 2;
  MDisps a{4, 2, nullptr, &hidden_a}, b{4, 2, nullptr, &hidden_b};
  SharedDisplacementPage a_owner, b_owner;
  auto first = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(first.data(), nullptr);
  auto *p = first.ensure_mutable();
  p[3][2] = 4;
  ASSERT_TRUE(high::replace_prepared(a, a_owner, std::move(first)));
  auto snapshot = a_owner;
  ASSERT_TRUE(high::exchange(a, a_owner, b, b_owner));
  EXPECT_EQ(a.disps, nullptr);
  EXPECT_EQ(b.disps, p);
  EXPECT_EQ(a.hidden, &hidden_a);
  EXPECT_EQ(b.hidden, &hidden_b);
  ASSERT_TRUE(high::release(b, b_owner));
  EXPECT_EQ(snapshot.data()[3][2], 4);
  EXPECT_EQ(snapshot.data(), p);
}

}  // namespace blender::bke::multires_layers::tests
