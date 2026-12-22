/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <cstring>
#include <atomic>
#include <thread>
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

TEST(MultiresSharedPageV00, ConcurrentImmutableOwners)
{
  auto master = SharedDisplacementPage::zeroed(64);
  ASSERT_NE(master.data(), nullptr);
  master.ensure_mutable()[63][2] = 7.0f;
  auto reader_a = master;
  auto reader_b = master;
  std::atomic<bool> start{false};
  std::atomic<bool> valid{true};
  auto read = [&](const SharedDisplacementPage &page) {
    while (!start.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 10000; ++i) {
      if (page.data()[63][2] != 7.0f) {
        valid.store(false, std::memory_order_relaxed);
      }
    }
  };
  std::thread a([&] { read(reader_a); });
  std::thread b([&] { read(reader_b); });
  start.store(true, std::memory_order_release);
  master.ensure_mutable()[63][2] = 11.0f;
  a.join();
  b.join();
  EXPECT_TRUE(valid.load());
  EXPECT_EQ(master.data()[63][2], 11.0f);
  EXPECT_EQ(reader_a.data(), reader_b.data());
  EXPECT_NE(master.data(), reader_a.data());
}

TEST(MultiresSharedPageV00, RepeatedDetachAndRelease)
{
  auto baseline = SharedDisplacementPage::zeroed(128);
  ASSERT_NE(baseline.data(), nullptr);
  const auto *original = baseline.data();
  for (int i = 0; i < 1000; ++i) {
    auto copy = baseline;
    EXPECT_EQ(copy.data(), original);
    copy.ensure_mutable()[127][2] = float(i + 1);
    EXPECT_NE(copy.data(), original);
    EXPECT_EQ(baseline.data()[127][2], 0.0f);
  }
  EXPECT_EQ(baseline.ensure_mutable(), original);
}

TEST(MultiresSharedPageV00, RetainedIndexUnlinksAliases)
{
  auto a = SharedDisplacementPage::zeroed(4);
  auto b = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(a.data(), nullptr);
  ASSERT_NE(b.data(), nullptr);
  a.ensure_mutable()[0][0] = 3.0f;
  auto retained = a;
  RetainedHighAddressIndex index;
  index.reserve(3);
  index.add(a);
  index.add(b);
  index.add(retained);
  index.finalize();
  float (*slots[4])[3] = {const_cast<float (*)[3]>(b.data()), nullptr,
                         const_cast<float (*)[3]>(a.data()),
                         const_cast<float (*)[3]>(a.data())};
  EXPECT_TRUE(index.unlink(slots[0]));
  EXPECT_FALSE(index.unlink(slots[1]));
  EXPECT_TRUE(index.unlink(slots[2]));
  EXPECT_TRUE(index.unlink(slots[3]));
  for (auto *slot : slots) {
    EXPECT_EQ(slot, nullptr);
  }
  a = {};
  EXPECT_EQ(retained.data()[0][0], 3.0f);
}

TEST(MultiresSharedPageV00, RetainedIndexPreservesForeignAndEmpty)
{
  auto page = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(page.data(), nullptr);
  float foreign[4][3] = {};
  auto *slot = foreign;
  RetainedHighAddressIndex index;
  index.add({});
  index.finalize();
  EXPECT_FALSE(index.unlink(slot));
  index.add(page);
  index.finalize();
  EXPECT_FALSE(index.unlink(slot));
  EXPECT_EQ(slot, foreign);
  EXPECT_EQ(page.data()[0][0], 0.0f);
}

}  // namespace blender::bke::multires_layers::tests
