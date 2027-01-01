/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <limits>
#include "testing/testing.h"
#include "multires_resident_directory_v01.hh"

namespace blender::bke::multires_layers::tests {

TEST(MultiresResidentDirectoryV01, AdoptAndRetire)
{
  ResidentDisplacementDirectory owner(2, 4);
  auto *data = MEM_new_array_zeroed<float[3]>(4, "M05 test adoption");
  ASSERT_NE(data, nullptr);
  auto *address = data;
  data[2][1] = -3.0f;
  ASSERT_TRUE(owner.adopt(1, data));
  EXPECT_EQ(data, nullptr);
  auto copy = owner;
  EXPECT_EQ(copy.page(1).data(), address);
  ASSERT_TRUE(owner.replace(1, nullptr));
  EXPECT_EQ(owner.page(1).data(), nullptr);
  EXPECT_EQ(copy.page(1).data(), address);
  EXPECT_TRUE(copy.page(1).is_exclusive());
  EXPECT_EQ(copy.page(1).data()[2][1], -3.0f);
}

TEST(MultiresResidentDirectoryV01, RejectAdoptionWithoutTakingOwnership)
{
  auto *data = MEM_new_array_zeroed<float[3]>(2, "M05 test reject");
  ASSERT_NE(data, nullptr);
  auto *address = data;
  SharedDisplacementPage page;
  EXPECT_FALSE(page.adopt(data, 0));
  EXPECT_FALSE(page.adopt(data, std::numeric_limits<int64_t>::max()));
  EXPECT_EQ(data, address);
  ASSERT_TRUE(page.adopt(data, 2));
  EXPECT_EQ(data, nullptr);
  auto *other = MEM_new_array_zeroed<float[3]>(2, "M05 test reject occupied");
  ASSERT_NE(other, nullptr);
  EXPECT_FALSE(page.adopt(other, 2));
  EXPECT_NE(other, nullptr);
  MEM_delete(other);
}

TEST(MultiresResidentDirectoryV01, RegionalDetachAndSparse)
{
  ResidentDisplacementDirectory owner(8, 4);
  const float values[4][3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {10, 11, 12}};
  ASSERT_TRUE(owner.replace(1, values));
  ASSERT_TRUE(owner.replace(3, values));
  auto reader = owner;
  ASSERT_TRUE(owner.replace(5, values));
  const auto *exclusive = owner.page(5).data();
  ASSERT_TRUE(owner.apply({{1, 1, {7, 8, 9}}, {5, 2, {3, 2, 1}}, {7, 0, {0, 0, 0}}}));
  EXPECT_NE(owner.page(1).data(), reader.page(1).data());
  EXPECT_EQ(owner.page(3).data(), reader.page(3).data());
  EXPECT_EQ(owner.page(5).data(), exclusive);
  EXPECT_EQ(owner.page(7).data(), nullptr);
  EXPECT_EQ(reader.page(1).data()[1][0], 4.0f);
  EXPECT_EQ(owner.page(1).data()[1][0], 7.0f);
  EXPECT_EQ(std::memcmp(owner.page(1).data()[0], values[0], sizeof(float[3])), 0);
}

TEST(MultiresResidentDirectoryV01, BitwiseIdentityAndReplacement)
{
  ResidentDisplacementDirectory owner(2, 2);
  const float values[2][3] = {{-0.0f, 1, 2}, {3, 4, 5}};
  ASSERT_TRUE(owner.replace(0, values));
  auto reader = owner;
  ASSERT_TRUE(owner.replace(0, values));
  ASSERT_TRUE(owner.apply({{0, 0, {-0.0f, 1, 2}}}));
  EXPECT_EQ(owner.page(0).data(), reader.page(0).data());
  const float next[2][3] = {{0, 1, 2}, {7, 8, 9}};
  ASSERT_TRUE(owner.replace(0, next));
  EXPECT_NE(owner.page(0).data(), reader.page(0).data());
  EXPECT_EQ(std::memcmp(owner.page(0).data(), next, sizeof(next)), 0);
  EXPECT_EQ(std::memcmp(reader.page(0).data(), values, sizeof(values)), 0);
  const auto *address = owner.page(0).data();
  ASSERT_TRUE(owner.replace(0, values));
  EXPECT_EQ(owner.page(0).data(), address);
}

TEST(MultiresResidentDirectoryV01, SparseSignedZero)
{
  ResidentDisplacementDirectory owner(2, 2);
  ASSERT_TRUE(owner.apply({{0, 0, {0, 0, 0}}, {1, 1, {-0.0f, 0, 0}}}));
  EXPECT_EQ(owner.page(0).data(), nullptr);
  ASSERT_NE(owner.page(1).data(), nullptr);
  const float negative_zero[3] = {-0.0f, 0, 0};
  EXPECT_EQ(std::memcmp(owner.page(1).data()[1], negative_zero, sizeof(negative_zero)), 0);
}

TEST(MultiresResidentDirectoryV01, FailedPreparationLeavesAllPagesUnchanged)
{
  ResidentDisplacementDirectory owner(4, 2);
  const float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(owner.replace(1, values));
  ASSERT_TRUE(owner.replace(2, values));
  auto reader = owner;
  ASSERT_TRUE(owner.replace(0, values));
  const auto *exclusive = owner.page(0).data();
  int allocations = 0;
  EXPECT_FALSE(owner.apply({{0, 0, {6, 6, 6}}, {1, 0, {7, 7, 7}}, {3, 0, {8, 8, 8}}},
                           [&](const float (*data)[3], const int64_t size) {
                             if (++allocations == 2) {
                               return SharedDisplacementPage{};
                             }
                             return SharedDisplacementPage::copy_of(data, size);
                           }));
  EXPECT_EQ(allocations, 2);
  EXPECT_EQ(owner.page(0).data(), exclusive);
  EXPECT_EQ(std::memcmp(owner.page(0).data(), values, sizeof(values)), 0);
  EXPECT_EQ(owner.page(1).data(), reader.page(1).data());
  EXPECT_EQ(owner.page(2).data(), reader.page(2).data());
  EXPECT_EQ(owner.page(3).data(), nullptr);
}

TEST(MultiresResidentDirectoryV01, InvalidEditsDoNotPublish)
{
  ResidentDisplacementDirectory owner(2, 2);
  EXPECT_FALSE(owner.apply({{0, 0, {1, 1, 1}}, {2, 0, {1, 1, 1}}}));
  EXPECT_FALSE(owner.apply({{0, -1, {1, 1, 1}}}));
  EXPECT_FALSE(owner.apply({{0, 2, {1, 1, 1}}}));
  EXPECT_FALSE(owner.apply({{1, 0, {1, 1, 1}}, {0, 0, {2, 2, 2}}}));
  EXPECT_FALSE(owner.apply({{0, 0, {1, 1, 1}}, {0, 0, {2, 2, 2}}}));
  EXPECT_EQ(owner.page(0).data(), nullptr);
  EXPECT_EQ(owner.page(1).data(), nullptr);
}

TEST(MultiresResidentDirectoryV01, SnapshotMetadataAndLifetime)
{
  ResidentDisplacementDirectory owner(1, 2);
  const float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(owner.replace(0, values));
  const ResidentLayerSnapshot snapshot{17, 4, 1, 0.75f, owner};
  const auto *original = snapshot.high.page(0).data();
  ASSERT_TRUE(owner.apply({{0, 0, {9, 9, 9}}}));
  ASSERT_TRUE(owner.replace(0, nullptr));
  EXPECT_EQ(snapshot.uid, 17);
  EXPECT_EQ(snapshot.level, 4);
  EXPECT_EQ(snapshot.flags, 1);
  EXPECT_EQ(snapshot.strength, 0.75f);
  EXPECT_EQ(snapshot.high.page(0).data(), original);
  EXPECT_EQ(std::memcmp(original, values, sizeof(values)), 0);
}

TEST(MultiresResidentDirectoryV01, DirectoryTransfer)
{
  ResidentDisplacementDirectory a(2, 2), b(3, 4);
  const float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(a.replace(1, values));
  const auto *address = a.page(1).data();
  a.swap(b);
  EXPECT_EQ(a.grids(), 3);
  EXPECT_EQ(a.samples_per_page(), 4);
  EXPECT_EQ(b.grids(), 2);
  EXPECT_EQ(b.samples_per_page(), 2);
  EXPECT_EQ(b.page(1).data(), address);
  EXPECT_TRUE(b.page(1).is_exclusive());
}

TEST(MultiresResidentDirectoryV01, RegionalAllocatorOnlyForChangedSharedOrAbsent)
{
  ResidentDisplacementDirectory owner(64, 2);
  const float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(owner.replace(1, values));
  ASSERT_TRUE(owner.replace(2, values));
  auto snapshot = owner;
  ASSERT_TRUE(owner.replace(3, values));
  int allocations = 0;
  ASSERT_TRUE(owner.apply({{1, 0, {1, 2, 3}}, {2, 0, {7, 8, 9}}, {2, 1, {9, 8, 7}},
                           {3, 0, {8, 8, 8}}, {40, 0, {0, 0, 0}}, {63, 1, {2, 2, 2}}},
                           [&](const float (*data)[3], const int64_t size) {
                             ++allocations;
                             return data ? SharedDisplacementPage::copy_of(data, size) :
                                           SharedDisplacementPage::zeroed(size);
                           }));
  EXPECT_EQ(allocations, 2);
  EXPECT_EQ(owner.page(1).data(), snapshot.page(1).data());
  EXPECT_NE(owner.page(2).data(), snapshot.page(2).data());
  EXPECT_EQ(owner.page(40).data(), nullptr);
  ASSERT_NE(owner.page(63).data(), nullptr);
}

}  // namespace blender::bke::multires_layers::tests
