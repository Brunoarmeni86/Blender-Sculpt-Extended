/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <cstring>
#include <limits>
#include "testing/testing.h"
#include "multires_resident_directory_v01.hh"

namespace blender::bke::multires_layers::tests {

using Directory = ResidentDisplacementDirectory;
using Mode = Directory::WriteMode;
using Result = Directory::WriteResult;
using Writable = std::vector<Directory::WritableGrid>;

TEST(MultiresResidentDirectoryV02, CompactOwner)
{
  EXPECT_EQ(sizeof(SharedDisplacementPage), sizeof(void *));
}

TEST(MultiresResidentDirectoryV02, MixedRegion)
{
  Directory master(8, 2);
  const float data[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(master.replace(0, data));
  ASSERT_TRUE(master.replace(1, data));
  ASSERT_TRUE(master.replace(2, data));
  ASSERT_TRUE(master.replace(5, data));
  auto snapshot = master;
  ASSERT_TRUE(master.replace(3, data));
  const auto *exclusive = master.page(3).data();
  int calls = 0, clones = 0, full = 0, sparse = 0;
  auto result = master.write_region(
      {{0, Mode::Partial}, {1, Mode::FullOverwrite}, {2, Mode::Clear},
       {3, Mode::Partial}, {6, Mode::Partial}},
      [&](const float (*old)[3], int64_t n, Mode mode) {
        ++calls;
        if (mode == Mode::FullOverwrite) {
          EXPECT_EQ(old, nullptr);
          ++full;
          return SharedDisplacementPage::uninitialized_for_overwrite(n);
        }
        if (old) {
          ++clones;
          return SharedDisplacementPage::copy_of(old, n);
        }
        ++sparse;
        return SharedDisplacementPage::zeroed(n);
      },
      [](const Writable &grids) noexcept {
        for (const auto &g : grids) {
          if (g.grid == 1) {
            for (int64_t i = 0; i < g.size; ++i) {
              g.data[i][0] = 9;
              g.data[i][1] = -0.0f;
              g.data[i][2] = 7;
            }
          }
          else {
            g.data[0][0] = 8;
          }
        }
      });
  EXPECT_EQ(result, Result::Success);
  EXPECT_EQ(calls, 3);
  EXPECT_EQ(clones, 1);
  EXPECT_EQ(full, 1);
  EXPECT_EQ(sparse, 1);
  EXPECT_NE(master.page(0).data(), snapshot.page(0).data());
  EXPECT_NE(master.page(1).data(), snapshot.page(1).data());
  EXPECT_EQ(master.page(2).data(), nullptr);
  EXPECT_EQ(master.page(3).data(), exclusive);
  EXPECT_EQ(master.page(4).data(), nullptr);
  EXPECT_EQ(master.page(5).data(), snapshot.page(5).data());
  EXPECT_EQ(master.page(7).data(), nullptr);
  EXPECT_EQ(master.page(0).data()[1][2], 6);
  EXPECT_EQ(master.page(6).data()[1][2], 0);
  EXPECT_EQ(master.page(1).data()[1][2], 7);
  for (size_t grid : {size_t(0), size_t(1), size_t(2), size_t(5)}) {
    EXPECT_EQ(std::memcmp(snapshot.page(grid).data(), data, sizeof(data)), 0);
  }
}

TEST(MultiresResidentDirectoryV02, FailureBeforePublication)
{
  Directory master(4, 2);
  const float data[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(master.replace(1, data));
  auto reader = master;
  ASSERT_TRUE(master.replace(0, data));
  const auto *exclusive = master.page(0).data();
  int attempts = 0, executed = 0;
  auto result = master.write_region(
      {{0, Mode::Partial}, {1, Mode::Partial}, {2, Mode::FullOverwrite}, {3, Mode::Clear}},
      [&](const float (*old)[3], int64_t size, Mode) {
        if (++attempts == 2) {
          throw std::bad_alloc();
        }
        return SharedDisplacementPage::copy_of(old, size);
      },
      [&](const Writable &) noexcept { ++executed; });
  EXPECT_EQ(result, Result::AllocationFailure);
  EXPECT_EQ(attempts, 2);
  EXPECT_EQ(executed, 0);
  EXPECT_EQ(master.page(0).data(), exclusive);
  EXPECT_EQ(master.page(1).data(), reader.page(1).data());
  EXPECT_EQ(master.page(2).data(), nullptr);
  EXPECT_EQ(std::memcmp(master.page(0).data(), data, sizeof(data)), 0);
}

TEST(MultiresResidentDirectoryV02, InvalidRequest)
{
  Directory master(2, 2);
  int executed = 0;
  auto kernel = [&](const Writable &) noexcept { ++executed; };
  EXPECT_EQ(master.write_region({{0, Mode::Partial}, {0, Mode::Clear}}, kernel),
            Result::InvalidRequest);
  EXPECT_EQ(master.write_region({{2, Mode::Partial}}, kernel), Result::InvalidRequest);
  EXPECT_EQ(master.write_region({{1, Mode::Partial}, {0, Mode::Partial}}, kernel),
            Result::InvalidRequest);
  EXPECT_EQ(master.write_region({{0, static_cast<Mode>(99)}}, kernel),
            Result::InvalidRequest);
  EXPECT_EQ(executed, 0);
  EXPECT_EQ(master.page(0).data(), nullptr);
}

TEST(MultiresResidentDirectoryV02, ExclusiveFullOverwrite)
{
  Directory master(1, 2);
  const float data[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(master.replace(0, data));
  const auto *address = master.page(0).data();
  int allocations = 0;
  auto result = master.write_region(
      {{0, Mode::FullOverwrite}},
      [&](const float (*)[3], int64_t, Mode) {
        ++allocations;
        return SharedDisplacementPage{};
      },
      [](const Writable &grids) noexcept {
        for (int64_t i = 0; i < grids[0].size; ++i) {
          grids[0].data[i][0] = 7;
          grids[0].data[i][1] = 8;
          grids[0].data[i][2] = 9;
        }
      });
  EXPECT_EQ(result, Result::Success);
  EXPECT_EQ(allocations, 0);
  EXPECT_EQ(master.page(0).data(), address);
  EXPECT_EQ(master.page(0).data()[1][2], 9);
}

TEST(MultiresResidentDirectoryV02, TransferWithExistingSnapshot)
{
  Directory master(2, 2), scratch(2, 2), incompatible(2, 3);
  const float data[2][3] = {{1, 2, 3}, {4, 5, 6}};
  const float other[2][3] = {{9, 8, 7}, {6, 5, 4}};
  ASSERT_TRUE(master.replace(0, data));
  ASSERT_TRUE(scratch.replace(1, other));
  auto snapshot = master;
  const auto *before = master.page(0).data();
  const auto *after = scratch.page(1).data();
  EXPECT_FALSE(master.exchange_page(0, incompatible, 1));
  ASSERT_TRUE(master.exchange_page(0, scratch, 1));
  EXPECT_EQ(master.page(0).data(), after);
  EXPECT_EQ(scratch.page(1).data(), before);
  EXPECT_EQ(snapshot.page(0).data(), before);
  ASSERT_TRUE(scratch.replace(1, nullptr));
  EXPECT_EQ(snapshot.page(0).data()[1][2], 6);
}

TEST(MultiresResidentDirectoryV02, OverflowRejected)
{
  Directory invalid(1, std::numeric_limits<int64_t>::max());
  EXPECT_EQ(invalid.write_region({{0, Mode::FullOverwrite}}, [](const Writable &) noexcept {}),
            Result::InvalidRequest);
  EXPECT_FALSE(invalid.apply({{0, 0, {1, 2, 3}}}));
  EXPECT_FALSE(invalid.replace(0, nullptr));
}

TEST(MultiresResidentDirectoryV02, ClearWithoutPayloadAllocation)
{
  Directory master(2, 2);
  const float data[2][3] = {{1, 2, 3}, {4, 5, 6}};
  ASSERT_TRUE(master.replace(1, data));
  auto snapshot = master;
  int allocations = 0;
  auto result = master.write_region(
      {{0, Mode::Clear}, {1, Mode::Clear}},
      [&](const float (*)[3], int64_t, Mode) {
        ++allocations;
        return SharedDisplacementPage{};
      },
      [](const Writable &grids) noexcept { EXPECT_TRUE(grids.empty()); });
  EXPECT_EQ(result, Result::Success);
  EXPECT_EQ(allocations, 0);
  EXPECT_EQ(master.page(0).data(), nullptr);
  EXPECT_EQ(master.page(1).data(), nullptr);
  EXPECT_EQ(snapshot.page(1).data()[0][0], 1);
}

}  // namespace blender::bke::multires_layers::tests
