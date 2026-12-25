/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <new>
#include <chrono>
#include <array>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include "testing/testing.h"
#include "multires_native_high_owner_v02.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_separate_correction_plan.hh"
#include "DNA_modifier_types.h"
#include "BLI_listbase.h"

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

TEST(MultiresNativeHighOwnerV02, LegacyPublishAndRelease)
{
  unsigned int hidden = 1;
  MDisps grid{4, 2, nullptr, &hidden};
  auto *staged = MEM_new_array_zeroed<float[3]>(4, "M05 legacy publish");
  ASSERT_NE(staged, nullptr);
  staged[2][1] = 9;
  const auto *original = staged;
  high::legacy_publish_missing(grid, staged);
  EXPECT_EQ(staged, nullptr);
  EXPECT_EQ(grid.disps, original);
  EXPECT_EQ(grid.disps[2][1], 9);
  high::legacy_release(grid);
  high::legacy_release(grid);
  EXPECT_EQ(grid.disps, nullptr);
  EXPECT_EQ(grid.hidden, &hidden);
  EXPECT_EQ(grid.level, 2);
}

TEST(MultiresNativeHighOwnerV02, LegacyExchangePreservesMetadata)
{
  unsigned int hidden_a = 1, hidden_b = 2;
  MDisps a{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 legacy exchange"), &hidden_a};
  MDisps b{4, 2, nullptr, &hidden_b};
  ASSERT_NE(a.disps, nullptr);
  const auto *original = a.disps;
  high::legacy_exchange(a, b);
  EXPECT_EQ(a.disps, nullptr);
  EXPECT_EQ(b.disps, original);
  EXPECT_EQ(a.hidden, &hidden_a);
  EXPECT_EQ(b.hidden, &hidden_b);
  high::legacy_release(b);
}

TEST(MultiresNativeHighOwnerV02, LegacyRemapTransfersCompleteDescriptor)
{
  unsigned int hidden = 5;
  MDisps src{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 legacy remap"), &hidden};
  MDisps dst{4, 2, nullptr, nullptr};
  ASSERT_NE(src.disps, nullptr);
  const auto *original = src.disps;
  high::legacy_transfer_descriptor(dst, src);
  EXPECT_EQ(dst.disps, original);
  EXPECT_EQ(dst.hidden, &hidden);
  EXPECT_EQ(dst.totdisp, 4);
  EXPECT_EQ(src.disps, nullptr);
  EXPECT_EQ(src.hidden, nullptr);
  EXPECT_EQ(src.totdisp, 0);
  high::legacy_release(dst);
}


TEST(MultiresNativeHighOwnerV02, DirectorySnapshotAndDetach)
{
  float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  MDisps source[2] = {{2, 1, values, nullptr}, {2, 1, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  auto snapshot = master;
  EXPECT_NE(master.data(), snapshot.data());
  EXPECT_NE(master.data()[0].disps, values);
  EXPECT_EQ(master.data()[0].disps, snapshot.data()[0].disps);
  auto *write = master.prepare_existing_write(0);
  ASSERT_NE(write, nullptr);
  write[0][0] = 9;
  EXPECT_EQ(snapshot.data()[0].disps[0][0], 1);
  EXPECT_EQ(master.data()[0].disps[0][0], 9);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  EXPECT_EQ(master.prepare_existing_write(1), nullptr);
  ASSERT_TRUE(master.replace(0, {}));
  EXPECT_EQ(snapshot.data()[0].disps[1][2], 6);
}

TEST(MultiresNativeHighOwnerV02, DirectoryRejectsHiddenBeforePublication)
{
  float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  unsigned int hidden = 1;
  MDisps source{2, 1, values, nullptr};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(&source, 1));
  const auto *old = master.data()[0].disps;
  source.hidden = &hidden;
  EXPECT_FALSE(master.initialize_from_legacy(&source, 1));
  EXPECT_EQ(master.data()[0].disps, old);
  EXPECT_EQ(master.data()[0].disps[1][2], 6);
}


TEST(MultiresNativeHighOwnerV02, RegionalExchangeRollback)
{
  float values[2][3] = {{1, 2, 3}, {4, 5, 6}};
  MDisps source[2] = {{2, 1, values, nullptr}, {2, 1, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  auto snapshot = master;
  auto replacement = SharedDisplacementPage::zeroed(2);
  ASSERT_NE(replacement.data(), nullptr);
  const auto *new_data = replacement.data();
  std::vector<high::NativeHighDirectory::StagedPage> staged;
  staged.push_back({0, {}});
  staged.push_back({1, std::move(replacement)});
  ASSERT_TRUE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, nullptr);
  EXPECT_EQ(master.data()[1].disps, new_data);
  EXPECT_EQ(staged[0].page.data(), snapshot.data()[0].disps);
  ASSERT_TRUE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, snapshot.data()[0].disps);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  EXPECT_EQ(staged[1].page.data(), new_data);
  staged.push_back({2, {}});
  EXPECT_FALSE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, snapshot.data()[0].disps);
  EXPECT_EQ(master.data()[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, DirectoryTakeExclusiveWithoutPayloadCopy)
{
  MDisps source[3] = {{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 take"), nullptr},
                      {4, 2, nullptr, nullptr},
                      {4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 take"), nullptr}};
  ASSERT_NE(source[0].disps, nullptr);
  ASSERT_NE(source[2].disps, nullptr);
  source[0].disps[1][2] = 7;
  source[2].disps[0][0] = 11;
  const auto *a = source[0].disps;
  const auto *b = source[2].disps;
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.take_exclusive_legacy(source, 3));
  EXPECT_EQ(source[0].disps, nullptr);
  EXPECT_EQ(source[2].disps, nullptr);
  EXPECT_EQ(master.data()[0].disps, a);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  EXPECT_EQ(master.data()[2].disps, b);
  auto snapshot = master;
  auto *write = master.prepare_existing_write(0);
  ASSERT_NE(write, nullptr);
  EXPECT_NE(write, a);
  write[1][2] = 13;
  EXPECT_EQ(snapshot.data()[0].disps[1][2], 7);
  EXPECT_EQ(master.data()[2].disps, b);
  auto moved = std::move(master);
  EXPECT_EQ(master.size(), 0);
  EXPECT_EQ(moved.data()[0].disps[1][2], 13);
}

TEST(MultiresNativeHighOwnerV02, DirectoryTakeRejectsDuplicateAndInvalidExtent)
{
  auto *values = MEM_new_array_zeroed<float[3]>(4, "M05 take reject");
  ASSERT_NE(values, nullptr);
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, values, nullptr}};
  high::NativeHighDirectory master(0);
  EXPECT_FALSE(master.take_exclusive_legacy(source, 2));
  EXPECT_EQ(source[0].disps, values);
  EXPECT_EQ(source[1].disps, values);
  source[1].disps = MEM_new_array_zeroed<float[3]>(4, "M05 take extent");
  ASSERT_NE(source[1].disps, nullptr);
  const auto *second = source[1].disps;
  source[1].totdisp = 1000000;
  EXPECT_FALSE(master.take_exclusive_legacy(source, 2));
  EXPECT_EQ(master.size(), 0);
  EXPECT_EQ(source[0].disps, values);
  EXPECT_EQ(source[1].disps, second);
  high::legacy_release(source[0]);
  high::legacy_release(source[1]);
}

TEST(MultiresNativeHighOwnerV02, RegionalExchangeRejectsDuplicateAndWrongExtent)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  const auto *old = master.data()[0].disps;
  std::vector<high::NativeHighDirectory::StagedPage> staged;
  staged.push_back({0, {}});
  staged.push_back({0, {}});
  EXPECT_FALSE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, old);
  staged[1].grid = 1;
  staged[1].page = SharedDisplacementPage::zeroed(3);
  ASSERT_NE(staged[1].page.data(), nullptr);
  EXPECT_FALSE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, old);
  EXPECT_EQ(master.data()[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, DirectoryExclusiveRoundTrip)
{
  MDisps source[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 return"), nullptr},
                      {4, 2, nullptr, nullptr}};
  ASSERT_NE(source[0].disps, nullptr);
  source[0].disps[2][1] = 17;
  const auto *original = source[0].disps;
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.take_exclusive_legacy(source, 2));
  ASSERT_TRUE(master.return_exclusive_legacy(source, 2));
  EXPECT_EQ(source[0].disps, original);
  EXPECT_EQ(source[0].disps[2][1], 17);
  EXPECT_EQ(source[1].disps, nullptr);
  EXPECT_EQ(master.data()[0].disps, nullptr);
  high::legacy_release(source[0]);
}

TEST(MultiresNativeHighOwnerV02, DirectoryReturnRejectsSharedAndInvalidDestination)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, values, nullptr}};
  MDisps destination[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  const auto *first = master.data()[0].disps;
  const auto *second = master.data()[1].disps;
  {
    auto snapshot = master;
    EXPECT_FALSE(master.return_exclusive_legacy(destination, 2));
    EXPECT_EQ(snapshot.data()[0].disps, first);
  }
  destination[1].totdisp = 3;
  EXPECT_FALSE(master.return_exclusive_legacy(destination, 2));
  EXPECT_EQ(destination[0].disps, nullptr);
  EXPECT_EQ(destination[1].disps, nullptr);
  EXPECT_EQ(master.data()[0].disps, first);
  EXPECT_EQ(master.data()[1].disps, second);
  destination[1].totdisp = 4;
  ASSERT_TRUE(master.return_exclusive_legacy(destination, 2));
  EXPECT_EQ(destination[0].disps, first);
  EXPECT_EQ(destination[1].disps, second);
  high::legacy_release(destination[0]);
  high::legacy_release(destination[1]);
}

TEST(MultiresNativeHighOwnerV02, LegacyExportPreservesSharedSnapshot)
{
  float values[4][3] = {};
  values[2][1] = 19;
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, nullptr, nullptr}};
  MDisps destination[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  auto snapshot = master;
  ASSERT_TRUE(master.copy_to_empty_legacy(destination, 2));
  ASSERT_NE(destination[0].disps, nullptr);
  EXPECT_NE(destination[0].disps, snapshot.data()[0].disps);
  EXPECT_EQ(destination[0].disps[2][1], 19);
  EXPECT_EQ(destination[1].disps, nullptr);
  destination[0].disps[2][1] = 23;
  EXPECT_EQ(snapshot.data()[0].disps[2][1], 19);
  EXPECT_FALSE(master.copy_to_empty_legacy(destination, 2));
  EXPECT_EQ(destination[0].disps[2][1], 23);
  high::legacy_release(destination[0]);
  destination[1].totdisp = 3;
  EXPECT_FALSE(master.copy_to_empty_legacy(destination, 2));
  EXPECT_EQ(destination[0].disps, nullptr);
  EXPECT_EQ(destination[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, RegionalPreparePublishAndRollback)
{
  float values[4][3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {10, 11, 12}};
  MDisps source[3] = {{4, 2, values, nullptr},
                      {4, 2, nullptr, nullptr},
                      {4, 2, values, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 3));
  auto snapshot = master;
  std::vector<high::NativeHighDirectory::StagedPage> staged;
  ASSERT_TRUE(master.prepare_region_write({0, 1}, staged));
  ASSERT_EQ(staged.size(), 2);
  EXPECT_EQ(staged[0].grid, 0);
  EXPECT_EQ(staged[1].grid, 1);
  EXPECT_EQ(staged[1].page.data(), nullptr);
  EXPECT_NE(staged[0].page.data(), snapshot.data()[0].disps);
  EXPECT_EQ(master.data()[0].disps, snapshot.data()[0].disps);
  auto *write = staged[0].page.ensure_mutable();
  ASSERT_NE(write, nullptr);
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 3; ++j) {
      EXPECT_EQ(write[i][j], values[i][j]);
    }
  }
  write[2][1] = 42;
  ASSERT_TRUE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps[2][1], 42);
  EXPECT_EQ(snapshot.data()[0].disps[2][1], 8);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  EXPECT_EQ(master.data()[2].disps, snapshot.data()[2].disps);
  ASSERT_TRUE(master.exchange_region(staged));
  EXPECT_EQ(master.data()[0].disps, snapshot.data()[0].disps);
  EXPECT_EQ(staged[0].page.data()[2][1], 42);
}

TEST(MultiresNativeHighOwnerV02, RegionalPrepareRejectsInvalidWithoutMutation)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  std::vector<high::NativeHighDirectory::StagedPage> staged;
  ASSERT_TRUE(master.prepare_region_write({0}, staged));
  const auto *old = staged[0].page.data();
  const auto *original = master.data()[0].disps;
  EXPECT_FALSE(master.prepare_region_write({0, 0}, staged));
  EXPECT_FALSE(master.prepare_region_write({1, 0}, staged));
  EXPECT_FALSE(master.prepare_region_write({0, 2}, staged));
  ASSERT_EQ(staged.size(), 1);
  EXPECT_EQ(staged[0].page.data(), old);
  EXPECT_EQ(master.data()[0].disps, original);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  ASSERT_TRUE(master.prepare_region_write({}, staged));
  EXPECT_TRUE(staged.empty());
  EXPECT_EQ(master.data()[0].disps, original);
}

TEST(MultiresNativeHighOwnerV02, CheckedRegionalWriteRejectsStaleBinding)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, values, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(master.prepare_checked_region_write({0, 1}, transaction));
  const auto *first = master.data()[0].disps;
  auto *write = master.prepare_existing_write(1);
  ASSERT_NE(write, nullptr);
  write[0][0] = 17;
  EXPECT_FALSE(master.publish_checked_region_write(transaction));
  EXPECT_EQ(master.data()[0].disps, first);
  EXPECT_EQ(master.data()[1].disps, write);
  EXPECT_EQ(master.data()[1].disps[0][0], 17);
  EXPECT_EQ(transaction.expected.size(), 2);
}

TEST(MultiresNativeHighOwnerV02, CheckedRegionalWritePublishOnceAndRollback)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(source, 2));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(master.prepare_checked_region_write({0, 1}, transaction));
  const auto *original = master.data()[0].disps;
  auto *write = transaction.staged[0].page.ensure_mutable();
  ASSERT_NE(write, nullptr);
  write[0][0] = 23;
  ASSERT_TRUE(master.publish_checked_region_write(transaction));
  EXPECT_EQ(master.data()[0].disps[0][0], 23);
  EXPECT_EQ(transaction.staged[0].page.data(), original);
  EXPECT_TRUE(transaction.expected.empty());
  EXPECT_FALSE(master.publish_checked_region_write(transaction));
  EXPECT_EQ(master.data()[0].disps[0][0], 23);
  ASSERT_TRUE(master.exchange_region(transaction.staged));
  EXPECT_EQ(master.data()[0].disps, original);
  EXPECT_EQ(master.data()[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, CheckedRegionalWriteRejectsForeignDirectoryAndLayout)
{
  MDisps source{4, 2, nullptr, nullptr};
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.initialize_from_legacy(&source, 1));
  auto other = master;
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(master.prepare_checked_region_write({0}, transaction));
  EXPECT_FALSE(other.publish_checked_region_write(transaction));
  source.totdisp = 9;
  source.level = 3;
  ASSERT_TRUE(master.initialize_from_legacy(&source, 1));
  EXPECT_FALSE(master.publish_checked_region_write(transaction));
  EXPECT_EQ(master.data()[0].totdisp, 9);
  EXPECT_EQ(master.data()[0].disps, nullptr);
  EXPECT_TRUE(transaction.prepared);
}

TEST(MultiresNativeHighOwnerV02, CheckedEmptyRegionalWriteIsConsumed)
{
  high::NativeHighDirectory master(0);
  high::NativeHighDirectory::RegionalWrite transaction;
  EXPECT_FALSE(master.publish_checked_region_write(transaction));
  ASSERT_TRUE(master.prepare_checked_region_write({}, transaction));
  ASSERT_TRUE(master.publish_checked_region_write(transaction));
  EXPECT_FALSE(master.publish_checked_region_write(transaction));
}

TEST(MultiresNativeHighOwnerV02, PrivateReaderRetainsHighAndPreservesHidden)
{
  unsigned int hidden = 7;
  float values[4][3] = {};
  values[2][1] = 19;
  MDisps source{4, 2, values, &hidden};
  MDisps destination{4, 2, nullptr, &hidden};
  {
    high::PrivateHighReaderBinding binding;
    {
      high::NativeHighDirectory owner(0);
      EXPECT_FALSE(owner.initialize_from_legacy(&source, 1));
      ASSERT_TRUE(owner.initialize_high_snapshot(&source, 1, true));
      EXPECT_EQ(owner.data()[0].hidden, nullptr);
      ASSERT_TRUE(binding.bind(owner, &destination, 1));
      EXPECT_EQ(destination.disps, owner.data()[0].disps);
      EXPECT_FALSE(binding.bind(owner, &destination, 1));
    }
    ASSERT_NE(destination.disps, nullptr);
    EXPECT_EQ(destination.disps[2][1], 19);
    EXPECT_EQ(destination.hidden, &hidden);
  }
  EXPECT_EQ(destination.disps, nullptr);
  EXPECT_EQ(destination.hidden, &hidden);
  EXPECT_EQ(source.disps, values);
}

TEST(MultiresNativeHighOwnerV02, PrivateReaderRejectsPartialBinding)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, values, nullptr}};
  MDisps destination[2] = {{4, 2, nullptr, nullptr}, {9, 3, nullptr, nullptr}};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(source, 2));
  high::PrivateHighReaderBinding binding;
  EXPECT_FALSE(binding.bind(owner, destination, 2));
  EXPECT_EQ(destination[0].disps, nullptr);
  EXPECT_EQ(destination[1].disps, nullptr);
  destination[1].totdisp = 4;
  destination[1].level = 2;
  ASSERT_TRUE(binding.bind(owner, destination, 2));
  ASSERT_TRUE(binding.reset());
  EXPECT_EQ(destination[0].disps, nullptr);
  EXPECT_EQ(destination[1].disps, nullptr);
  EXPECT_TRUE(binding.reset());
}

TEST(MultiresNativeHighOwnerV02, CheckedWriteRejectsIdenticalSparseReconstruction)
{
  MDisps source{4, 2, nullptr, nullptr};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(owner.prepare_checked_region_write({0}, transaction));
  transaction.staged[0].page = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(transaction.staged[0].page.data(), nullptr);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  EXPECT_FALSE(owner.publish_checked_region_write(transaction));
  EXPECT_EQ(owner.data()[0].disps, nullptr);
  EXPECT_TRUE(transaction.prepared);
}

TEST(MultiresNativeHighOwnerV02, CheckedWriteRejectsMoveAndRestore)
{
  MDisps source{4, 2, nullptr, nullptr};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(owner.prepare_checked_region_write({0}, transaction));
  auto moved = std::move(owner);
  EXPECT_FALSE(moved.publish_checked_region_write(transaction));
  owner = std::move(moved);
  EXPECT_FALSE(owner.publish_checked_region_write(transaction));
  EXPECT_EQ(owner.data()[0].disps, nullptr);
  ASSERT_TRUE(owner.prepare_checked_region_write({0}, transaction));
  ASSERT_TRUE(owner.publish_checked_region_write(transaction));
}

TEST(MultiresNativeHighOwnerV02, PrivateReaderRecoversMetadataDrift)
{
  float values[4][3] = {};
  unsigned int hidden = 3;
  MDisps source{4, 2, values, nullptr};
  MDisps destination{4, 2, nullptr, &hidden};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  high::PrivateHighReaderBinding binding;
  ASSERT_TRUE(binding.bind(owner, &destination, 1));
  destination.level = 3;
  destination.totdisp = 9;
  ASSERT_TRUE(binding.reset());
  EXPECT_EQ(destination.disps, nullptr);
  EXPECT_EQ(destination.hidden, &hidden);
  EXPECT_EQ(destination.level, 3);
  EXPECT_EQ(destination.totdisp, 9);
  EXPECT_NE(owner.data()[0].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, PrivateReaderRecoveryRejectsForeignPointerAtomically)
{
  float values[4][3] = {};
  MDisps source[2] = {{4, 2, values, nullptr}, {4, 2, values, nullptr}};
  MDisps destination[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(source, 2));
  ASSERT_TRUE(owner.bind_private_reader(destination, 2));
  auto *first = destination[0].disps;
  auto *second = destination[1].disps;
  destination[1].disps = values;
  EXPECT_FALSE(owner.recover_private_reader(destination, 2));
  EXPECT_EQ(destination[0].disps, first);
  EXPECT_EQ(destination[1].disps, values);
  destination[1].disps = second;
  destination[0].disps = nullptr;
  ASSERT_TRUE(owner.recover_private_reader(destination, 2));
  EXPECT_EQ(destination[0].disps, nullptr);
  EXPECT_EQ(destination[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, HighOnlyTransferPreservesHidden)
{
  unsigned int hidden = 7;
  MDisps source{4, 2, MEM_new_array_zeroed<float[3]>(4, "M05 High transfer"), &hidden};
  auto *original = source.disps;
  ASSERT_NE(original, nullptr);
  original[1][2] = 19;
  high::NativeHighDirectory owner(0);
  EXPECT_FALSE(owner.take_exclusive_legacy(&source, 1));
  ASSERT_TRUE(owner.take_exclusive_high(&source, 1, true));
  EXPECT_EQ(source.disps, nullptr);
  EXPECT_EQ(source.hidden, &hidden);
  EXPECT_EQ(owner.data()[0].disps, original);
  EXPECT_EQ(owner.data()[0].hidden, nullptr);
  {
    auto snapshot = owner;
    EXPECT_FALSE(owner.return_exclusive_high(&source, 1, true));
    EXPECT_EQ(source.disps, nullptr);
    EXPECT_EQ(snapshot.data()[0].disps, original);
  }
  EXPECT_FALSE(owner.return_exclusive_legacy(&source, 1));
  ASSERT_TRUE(owner.return_exclusive_high(&source, 1, true));
  EXPECT_EQ(source.disps, original);
  EXPECT_EQ(source.hidden, &hidden);
  EXPECT_EQ(source.disps[1][2], 19);
  EXPECT_EQ(owner.data()[0].disps, nullptr);
  high::legacy_release(source);
}

TEST(MultiresNativeHighOwnerV02, CheckedWriteRejectsSparseExchangeABA)
{
  MDisps source{4, 2, nullptr, nullptr};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(owner.prepare_checked_region_write({0}, transaction));
  std::vector<high::NativeHighDirectory::StagedPage> staged;
  staged.push_back({0, SharedDisplacementPage::zeroed(4)});
  ASSERT_NE(staged[0].page.data(), nullptr);
  ASSERT_TRUE(owner.exchange_region(staged));
  ASSERT_TRUE(owner.exchange_region(staged));
  EXPECT_EQ(owner.data()[0].disps, nullptr);
  EXPECT_FALSE(owner.publish_checked_region_write(transaction));
}

TEST(MultiresNativeHighOwnerV02, CheckedWriteRejectsInterveningManagedWrite)
{
  float values[4][3] = {};
  MDisps source{4, 2, values, nullptr};
  high::NativeHighDirectory owner(0);
  ASSERT_TRUE(owner.initialize_from_legacy(&source, 1));
  high::NativeHighDirectory::RegionalWrite transaction;
  ASSERT_TRUE(owner.prepare_checked_region_write({0}, transaction));
  auto *write = owner.prepare_existing_write(0);
  ASSERT_NE(write, nullptr);
  write[0][0] = 17;
  EXPECT_FALSE(owner.publish_checked_region_write(transaction));
  EXPECT_EQ(owner.data()[0].disps[0][0], 17);
}

TEST(MultiresNativeHighOwnerV02, LegacyCopyPreservesExtentAndHidden)
{
  unsigned int hidden = 7;
  MDisps source{4, 2, nullptr, nullptr};
  MDisps dest{4, 2, nullptr, &hidden};
  high::legacy_allocate_missing(source, 8, true, "M05 legacy extent");
  ASSERT_NE(source.disps, nullptr);
  source.disps[7][2] = 9.0f;
  uint64_t bytes = 0;
  bool registered = false;
  high::legacy_copy_high(dest, source, &bytes, [&](float (*p)[3]) {
    EXPECT_EQ(dest.disps, nullptr);
    registered = true;
    return p;
  });
  ASSERT_NE(dest.disps, nullptr);
  EXPECT_TRUE(registered);
  EXPECT_NE(dest.disps, source.disps);
  EXPECT_EQ(bytes, MEM_allocN_len(source.disps));
  EXPECT_EQ(MEM_allocN_len(dest.disps), MEM_allocN_len(source.disps));
  EXPECT_EQ(std::memcmp(dest.disps, source.disps, bytes), 0);
  EXPECT_EQ(dest.hidden, &hidden);
  high::legacy_release(source);
  EXPECT_EQ(dest.disps[7][2], 9.0f);
  high::legacy_release(dest);
}

TEST(MultiresNativeHighOwnerV02, LegacyCopyRegistrationFailureDoesNotPublish)
{
  MDisps source{4, 2, nullptr, nullptr};
  MDisps dest{4, 2, nullptr, nullptr};
  high::legacy_allocate_missing(source, 4, true, "M05 legacy rollback");
  ASSERT_NE(source.disps, nullptr);
  auto *original = source.disps;
  EXPECT_THROW(high::legacy_copy_high(dest, source, nullptr, [](float (*p)[3]) -> float (*)[3] {
    MEM_delete(p);
    throw std::bad_alloc();
  }), std::bad_alloc);
  EXPECT_EQ(dest.disps, nullptr);
  EXPECT_EQ(source.disps, original);
  high::legacy_release(source);
}

TEST(MultiresNativeHighOwnerV02, MixedMaterializationTransfersOnlyExclusivePages)
{
  unsigned int hidden = 17;
  MDisps source[3] = {{4, 2, MEM_new_array_zeroed<float[3]>(6, "High capacity"), nullptr},
                      {4, 2, MEM_new_array_zeroed<float[3]>(4, "High exclusive"), nullptr},
                      {4, 2, nullptr, nullptr}};
  ASSERT_NE(source[0].disps, nullptr);
  ASSERT_NE(source[1].disps, nullptr);
  source[0].disps[0][0] = 5;
  source[0].disps[5][2] = 19;
  source[1].disps[0][0] = 7;
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.take_exclusive_legacy(source, 3));
  auto snapshot = master;
  ASSERT_TRUE(snapshot.replace(1, {}));
  const auto *shared = master.data()[0].disps;
  const auto *exclusive = master.data()[1].disps;
  MDisps dst[3] = {{4, 2, nullptr, &hidden}, {3, 2, nullptr, nullptr},
                   {4, 2, nullptr, nullptr}};
  EXPECT_FALSE(master.materialize_to_empty_legacy(dst, 3, true));
  EXPECT_EQ(master.data()[0].disps, shared);
  EXPECT_EQ(dst[1].disps, nullptr);
  dst[1].totdisp = 4;
  ASSERT_TRUE(master.materialize_to_empty_legacy(dst, 3, true));
  EXPECT_NE(dst[0].disps, shared);
  EXPECT_EQ(dst[1].disps, exclusive);
  EXPECT_EQ(dst[2].disps, nullptr);
  EXPECT_EQ(dst[0].hidden, &hidden);
  EXPECT_EQ(MEM_allocN_len(dst[0].disps), MEM_allocN_len(shared));
  EXPECT_EQ(dst[0].disps[5][2], 19);
  dst[0].disps[0][0] = 9;
  EXPECT_EQ(snapshot.data()[0].disps[0][0], 5);
  EXPECT_EQ(master.data()[0].disps, nullptr);
  EXPECT_EQ(master.data()[1].disps, nullptr);
  high::legacy_release(dst[0]);
  high::legacy_release(dst[1]);
}

TEST(MultiresNativeHighOwnerV02, OrdinaryCopyReusesOnlyRetiredExclusiveDestination)
{
  MultiresModifierData src{}, dst{};
  auto *from = MEM_new<MultiresSculptLayer>("High reuse src");
  auto *old = MEM_new<MultiresSculptLayer>("High reuse dst");
  from->sculpt_uid = old->sculpt_uid = 1;
  from->level = old->level = 2;
  from->grids_num = old->grids_num = 3;
  from->disps = MEM_new_array_zeroed<MDisps>(3, "High reuse src descriptors");
  old->disps = MEM_new_array_zeroed<MDisps>(3, "High reuse dst descriptors");
  for (int i = 0; i < 3; ++i) {
    from->disps[i].level = old->disps[i].level = 2;
    from->disps[i].totdisp = old->disps[i].totdisp = 4;
  }
  from->disps[0].disps = MEM_new_array_zeroed<float[3]>(6, "High reuse capacity src");
  old->disps[0].disps = MEM_new_array_zeroed<float[3]>(6, "High reuse capacity dst");
  from->disps[1].disps = MEM_new_array_zeroed<float[3]>(4, "High reuse unmatched src");
  old->disps[1].disps = MEM_new_array_zeroed<float[3]>(5, "High reuse unmatched dst");
  old->disps[2].disps = MEM_new_array_zeroed<float[3]>(4, "High reuse sparse dst");
  from->disps[0].disps[5][2] = 31;
  from->disps[1].disps[0][1] = 7;
  auto *reused = old->disps[0].disps;
  BLI_addtail(&src.sculpt_layers, from);
  BLI_addtail(&dst.sculpt_layers, old);
  copy_after_generic(dst, src, true, [&]() { clear(dst); });
  auto *result = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
  ASSERT_NE(result, nullptr);
  EXPECT_EQ(result->disps[0].disps, reused);
  EXPECT_NE(result->disps[0].disps, from->disps[0].disps);
  EXPECT_EQ(result->disps[0].disps[5][2], 31);
  EXPECT_EQ(result->disps[1].disps[0][1], 7);
  EXPECT_EQ(result->disps[2].disps, nullptr);
  result->disps[0].disps[5][2] = 47;
  EXPECT_EQ(from->disps[0].disps[5][2], 31);
  clear(dst);
  clear(src);
}

TEST(MultiresNativeHighOwnerV02, RepeatedPopulatedDestinationReusePreservesIsolation)
{
  MultiresModifierData src{}, dst{};
  auto *from = MEM_new<MultiresSculptLayer>("H02 repeated source");
  from->sculpt_uid = 17;
  from->level = 2;
  from->grids_num = 1;
  from->disps = MEM_new_array_zeroed<MDisps>(1, "H02 source directory");
  from->disps[0].level = 2;
  from->disps[0].totdisp = 4;
  from->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H02 source page");
  BLI_addtail(&src.sculpt_layers, from);

  auto *previous = MEM_new<MultiresSculptLayer>("H02 repeated destination");
  previous->sculpt_uid = from->sculpt_uid;
  previous->level = from->level;
  previous->grids_num = 1;
  previous->disps = MEM_new_array_zeroed<MDisps>(1, "H02 destination directory");
  previous->disps[0].level = 2;
  previous->disps[0].totdisp = 4;
  previous->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H02 destination page");
  BLI_addtail(&dst.sculpt_layers, previous);

  for (int iteration = 0; iteration < 8; ++iteration) {
    auto *before = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
    ASSERT_NE(before, nullptr);
    auto *retired_page = before->disps[0].disps;
    ASSERT_NE(retired_page, nullptr);
    from->disps[0].disps[0][0] = float(iteration + 1);
    copy_after_generic(dst, src, true, [&]() { clear(dst); });
    auto *after = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->disps[0].disps, retired_page);
    EXPECT_EQ(after->disps[0].disps[0][0], float(iteration + 1));
    after->disps[0].disps[0][0] = -1.0f;
    EXPECT_EQ(from->disps[0].disps[0][0], float(iteration + 1));
  }
  clear(dst);
  clear(src);
}

TEST(MultiresNativeHighOwnerV02, ReorderedDestinationLayersReuseByUniqueUid)
{
  MultiresModifierData src{}, dst{};
  auto make_layer = [](const int uid, const float value) {
    auto *layer = MEM_new<MultiresSculptLayer>("H04 UID reuse layer");
    layer->sculpt_uid = uid;
    layer->level = 2;
    layer->grids_num = 1;
    layer->disps = MEM_new_array_zeroed<MDisps>(1, "H04 UID reuse directory");
    layer->disps[0].level = 2;
    layer->disps[0].totdisp = 4;
    layer->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H04 UID reuse page");
    layer->disps[0].disps[0][0] = value;
    return layer;
  };
  BLI_addtail(&src.sculpt_layers, make_layer(71, 71.0f));
  BLI_addtail(&src.sculpt_layers, make_layer(72, 72.0f));
  /* Deliberately reverse the destination order. */
  auto *old72 = make_layer(72, -72.0f);
  auto *old71 = make_layer(71, -71.0f);
  BLI_addtail(&dst.sculpt_layers, old72);
  BLI_addtail(&dst.sculpt_layers, old71);
  auto *page72 = old72->disps[0].disps;
  auto *page71 = old71->disps[0].disps;
  copy_after_generic(dst, src, true, [&]() { clear(dst); });
  auto *new71 = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
  ASSERT_NE(new71, nullptr);
  auto *new72 = new71->next;
  ASSERT_NE(new72, nullptr);
  EXPECT_EQ(new71->sculpt_uid, 71);
  EXPECT_EQ(new72->sculpt_uid, 72);
  EXPECT_EQ(new71->disps[0].disps, page71);
  EXPECT_EQ(new72->disps[0].disps, page72);
  EXPECT_EQ(new71->disps[0].disps[0][0], 71.0f);
  EXPECT_EQ(new72->disps[0].disps[0][0], 72.0f);
  new71->disps[0].disps[0][0] = -1.0f;
  auto *source71 = static_cast<MultiresSculptLayer *>(src.sculpt_layers.first);
  EXPECT_EQ(source71->disps[0].disps[0][0], 71.0f);
  clear(dst);
  clear(src);
}

TEST(MultiresNativeHighOwnerV02, EmptyDestinationUsesManagedCoWFallback)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresModifierData src{}, dst{};
  auto *master = MEM_new<MultiresSculptLayer>("H04 managed empty source");
  master->sculpt_uid = 81;
  master->level = 1;
  master->grids_num = 1;
  master->disps = MEM_new_array_zeroed<MDisps>(1, "H04 managed source directory");
  master->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "H04 managed source page"), nullptr};
  master->disps[0].disps[0][0] = 81.0f;
  BLI_addtail(&src.sculpt_layers, master);
  ASSERT_TRUE(Runtime::adopt(*master));
  auto *source_page = master->disps[0].disps;
  /* H02 cannot reuse an empty destination, but explicit managed sharing
   * can create a detached CoW reader without copying the HIGH payload. */
  copy_after_generic(dst, src, true, [&]() { clear(dst); }, true);
  auto *reader = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
  ASSERT_NE(reader, nullptr);
  ASSERT_TRUE(Runtime::valid_binding(*reader));
  EXPECT_EQ(reader->disps[0].disps, source_page);
  EXPECT_EQ(reader->disps[0].disps[0][0], 81.0f);
  Runtime::RegionalWrite region;
  ASSERT_TRUE(Runtime::prepare_region(*master, {0}, region));
  auto *write = Runtime::staged_write(*master, region, 0);
  ASSERT_NE(write, nullptr);
  write[0][0] = 99.0f;
  ASSERT_TRUE(Runtime::publish_region(*master, region));
  EXPECT_NE(master->disps[0].disps, reader->disps[0].disps);
  EXPECT_EQ(reader->disps[0].disps[0][0], 81.0f);
  EXPECT_EQ(master->disps[0].disps[0][0], 99.0f);
  clear(dst);
  clear(src);
}

TEST(MultiresNativeHighOwnerV02, PopulatedDestinationCopyABMeasurement)
{
  /* This is a bounded native microbenchmark, not an L5 scene benchmark.
   * Each lane starts with its own populated, exclusively owned destination. */
  constexpr int grids = 128;
  constexpr int samples = 256;
  constexpr int iterations = 12;
  MultiresModifierData src{};
  auto *from = MEM_new<MultiresSculptLayer>("H02 AB source");
  from->sculpt_uid = 29;
  from->level = 2;
  from->grids_num = grids;
  from->disps = MEM_new_array_zeroed<MDisps>(grids, "H02 AB source directory");
  for (int i = 0; i < grids; ++i) {
    from->disps[i].level = 2;
    from->disps[i].totdisp = samples;
    from->disps[i].disps = MEM_new_array_zeroed<float[3]>(samples, "H02 AB source page");
    from->disps[i].disps[0][0] = float(i + 1);
  }
  BLI_addtail(&src.sculpt_layers, from);
  for (int lane = 0; lane < 2; ++lane) {
    const bool reuse = lane == 1;
    MultiresModifierData dst{};
    auto *old = MEM_new<MultiresSculptLayer>("H02 AB destination");
    old->sculpt_uid = from->sculpt_uid;
    old->level = from->level;
    old->grids_num = grids;
    old->disps = MEM_new_array_zeroed<MDisps>(grids, "H02 AB destination directory");
    for (int i = 0; i < grids; ++i) {
      old->disps[i].level = 2;
      old->disps[i].totdisp = samples;
      old->disps[i].disps = MEM_new_array_zeroed<float[3]>(samples, "H02 AB destination page");
    }
    BLI_addtail(&dst.sculpt_layers, old);
    int reused_pages = 0;
    int reused_grid_pages = 0;
    int unexpected_aliases = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int iteration = 0; iteration < iterations; ++iteration) {
      auto *before = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
      ASSERT_NE(before, nullptr);
      auto *first_page = before->disps[0].disps;
      std::array<float (*)[3], grids> prior_pages{};
      for (int i = 0; i < grids; ++i) {
        prior_pages[i] = before->disps[i].disps;
      }
      from->disps[0].disps[0][1] = float(iteration + 1);
      copy_after_generic(dst, src, reuse, [&]() { clear(dst); });
      auto *after = static_cast<MultiresSculptLayer *>(dst.sculpt_layers.first);
      ASSERT_NE(after, nullptr);
      ASSERT_NE(after->disps, nullptr);
      ASSERT_NE(after->disps[0].disps, nullptr);
      if (after->disps[0].disps == first_page) {
        ++reused_pages;
      }
      EXPECT_EQ(after->disps[0].disps[0][1], float(iteration + 1));
      EXPECT_EQ(after->disps[grids - 1].disps[0][0], float(grids));
      for (int i = 0; i < grids; ++i) {
        reused_grid_pages += int(after->disps[i].disps == prior_pages[i]);
        unexpected_aliases += int(after->disps[i].disps == from->disps[i].disps);
        EXPECT_EQ(after->disps[i].disps[0][0], float(i + 1));
      }
      EXPECT_EQ(unexpected_aliases, 0);
      after->disps[0].disps[0][1] = -1.0f;
      EXPECT_EQ(from->disps[0].disps[0][1], float(iteration + 1));
    }
    const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now() - start)
                                .count();
    std::printf("[HIGH_COW01_POPULATED_AB] lane=%s iterations=%d grids=%d samples=%d "
                "elapsed_us=%lld reused_first_pages=%d reused_grid_pages=%d aliases=%d payload_bytes=%llu\n",
                reuse ? "reuse" : "ordinary", iterations, grids, samples,
                static_cast<long long>(elapsed_us), reused_pages, reused_grid_pages, unexpected_aliases,
                static_cast<unsigned long long>(grids) * samples * sizeof(float[3]));
    std::fflush(stdout);
    if (reuse) {
      EXPECT_EQ(reused_pages, iterations);
      EXPECT_EQ(reused_grid_pages, grids * iterations);
    }
    EXPECT_EQ(unexpected_aliases, 0);
    clear(dst);
  }
  clear(src);
}

TEST(MultiresNativeHighOwnerV02, DetachedOwnerTransfersExclusiveAndPreservesHidden)
{
  unsigned int hidden = 7;
  MDisps source{4, 2, MEM_new_array_zeroed<float[3]>(4, "H05 exclusive"), &hidden};
  auto *original = source.disps;
  ASSERT_NE(original, nullptr);
  original[1][2] = 19;
  high::DetachedHighOwner owner;
  ASSERT_TRUE(owner.adopt(&source, 1));
  EXPECT_EQ(source.disps, nullptr);
  EXPECT_EQ(source.hidden, &hidden);
  EXPECT_EQ(owner.directory().data()[0].disps, original);
  EXPECT_FALSE(owner.adopt(&source, 1));
  ASSERT_TRUE(owner.materialize());
  EXPECT_EQ(source.disps, original);
  EXPECT_EQ(source.disps[1][2], 19);
  EXPECT_EQ(source.hidden, &hidden);
  EXPECT_TRUE(owner.materialize());
  high::legacy_release(source);
}

TEST(MultiresNativeHighOwnerV02, DetachedOwnerMaterializesSharedSnapshot)
{
  MDisps source{4, 2, MEM_new_array_zeroed<float[3]>(6, "H05 shared"), nullptr};
  ASSERT_NE(source.disps, nullptr);
  source.disps[0][0] = 11;
  source.disps[5][2] = 31;
  high::DetachedHighOwner owner;
  ASSERT_TRUE(owner.adopt(&source, 1));
  auto snapshot = owner.directory();
  source.totdisp = 9;
  EXPECT_FALSE(owner.materialize());
  EXPECT_EQ(source.disps, nullptr);
  source.totdisp = 4;
  ASSERT_TRUE(owner.materialize());
  ASSERT_NE(source.disps, nullptr);
  EXPECT_NE(source.disps, snapshot.data()[0].disps);
  EXPECT_EQ(source.disps[5][2], 31);
  source.disps[0][0] = 23;
  EXPECT_EQ(snapshot.data()[0].disps[0][0], 11);
  high::legacy_release(source);
}

TEST(MultiresNativeHighOwnerV02, DetachedOwnerRejectsDuplicateAddresses)
{
  auto *raw = MEM_new_array_zeroed<float[3]>(4, "H05 duplicate");
  ASSERT_NE(raw, nullptr);
  MDisps source[2] = {{4, 2, raw, nullptr}, {4, 2, raw, nullptr}};
  high::DetachedHighOwner owner;
  EXPECT_FALSE(owner.adopt(source, 2));
  EXPECT_EQ(source[0].disps, raw);
  EXPECT_EQ(source[1].disps, raw);
  source[1].disps = nullptr;
  high::legacy_release(source[0]);
}

TEST(MultiresNativeHighOwnerV02, SharedDetachPreservesFullAllocation)
{
  MDisps grid{4, 2, MEM_new_array_zeroed<float[3]>(6, "H05 capacity"), nullptr};
  ASSERT_NE(grid.disps, nullptr);
  grid.disps[5][1] = 37.0f;
  high::NativeHighDirectory master(0);
  ASSERT_TRUE(master.take_exclusive_legacy(&grid, 1));
  auto snapshot = master;
  auto *writable = master.prepare_existing_write(0);
  ASSERT_NE(writable, nullptr);
  EXPECT_NE(writable, snapshot.data()[0].disps);
  EXPECT_EQ(MEM_allocN_len(writable), MEM_allocN_len(snapshot.data()[0].disps));
  EXPECT_EQ(writable[5][1], 37.0f);
  writable[5][1] = 51.0f;
  EXPECT_EQ(snapshot.data()[0].disps[5][1], 37.0f);
  ASSERT_TRUE(master.return_exclusive_legacy(&grid, 1));
  EXPECT_EQ(grid.disps[5][1], 51.0f);
  high::legacy_release(grid);
}

TEST(MultiresNativeHighOwnerV02, DetachedLayersShareThenPublishRegionalCopy)
{
  unsigned int hidden = 3;
  MDisps master_slots[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(6, "H05 region"), &hidden},
                           {4, 2, nullptr, nullptr}};
  ASSERT_NE(master_slots[0].disps, nullptr);
  master_slots[0].disps[5][2] = 19.0f;
  MDisps copy_slots[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::DetachedHighOwner master, evaluated;
  ASSERT_TRUE(master.adopt(master_slots, 2));
  ASSERT_TRUE(evaluated.share_from(master, copy_slots, 2));
  const auto *old = master.directory().data()[0].disps;
  EXPECT_EQ(old, evaluated.directory().data()[0].disps);
  EXPECT_EQ(master_slots[0].disps, nullptr);
  EXPECT_EQ(copy_slots[0].disps, nullptr);
  high::DetachedHighOwner::RegionalWrite tx;
  ASSERT_TRUE(master.prepare_region({0, 1}, tx));
  auto *changed = master.staged_write(tx, 0);
  auto *sparse = master.staged_write(tx, 1);
  ASSERT_NE(changed, nullptr);
  ASSERT_NE(sparse, nullptr);
  EXPECT_EQ(changed[5][2], 19.0f);
  changed[5][2] = 23.0f;
  sparse[0][0] = 11.0f;
  master_slots[0].totdisp = 5;
  EXPECT_FALSE(master.publish_region(tx));
  EXPECT_EQ(master.directory().data()[0].disps, old);
  master_slots[0].totdisp = 4;
  ASSERT_TRUE(master.publish_region(tx));
  EXPECT_FALSE(master.publish_region(tx));
  EXPECT_EQ(evaluated.directory().data()[0].disps[5][2], 19.0f);
  EXPECT_EQ(evaluated.directory().data()[1].disps, nullptr);
  ASSERT_TRUE(master.materialize());
  ASSERT_TRUE(evaluated.materialize());
  EXPECT_NE(master_slots[0].disps, copy_slots[0].disps);
  EXPECT_EQ(master_slots[0].disps[5][2], 23.0f);
  EXPECT_EQ(copy_slots[0].disps[5][2], 19.0f);
  EXPECT_EQ(master_slots[1].disps[0][0], 11.0f);
  EXPECT_EQ(copy_slots[1].disps, nullptr);
  EXPECT_EQ(master_slots[0].hidden, &hidden);
  high::legacy_release(master_slots[0]);
  high::legacy_release(master_slots[1]);
  high::legacy_release(copy_slots[0]);
}

TEST(MultiresNativeHighOwnerV02, LayerReaderRetainsTokensAcrossSourceRetirement)
{
  MDisps layout[3] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr},
                      {4, 2, nullptr, nullptr}};
  high::PrivateHighReaderBinding binding;
  const float (*address)[3] = nullptr;
  {
    std::vector<SharedDisplacementPage> tokens(3);
    tokens[0] = SharedDisplacementPage::zeroed(4);
    ASSERT_NE(tokens[0].data(), nullptr);
    tokens[0].exclusive_mutable()[1][2] = 59.0f;
    tokens[1] = tokens[0];
    address = tokens[0].data();
    high::NativeHighDirectory owner(0);
    ASSERT_TRUE(owner.retain_high_snapshot(layout, 3, tokens));
    ASSERT_TRUE(binding.bind_owned(std::move(owner), layout, 3));
  }
  EXPECT_EQ(layout[0].disps, address);
  EXPECT_EQ(layout[1].disps, address);
  EXPECT_EQ(layout[2].disps, nullptr);
  EXPECT_EQ(layout[0].disps[1][2], 59.0f);
  ASSERT_TRUE(binding.reset());
  EXPECT_EQ(layout[0].disps, nullptr);
  EXPECT_EQ(layout[1].disps, nullptr);
  EXPECT_TRUE(binding.reset());
}

TEST(MultiresNativeHighOwnerV02, LayerReaderRefusesMismatchedTokenBeforeBinding)
{
  MDisps layout[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  std::vector<SharedDisplacementPage> tokens(2);
  tokens[0] = SharedDisplacementPage::zeroed(4);
  tokens[1] = SharedDisplacementPage::zeroed(5);
  high::NativeHighDirectory owner(0);
  EXPECT_FALSE(owner.retain_high_snapshot(layout, 2, tokens));
  EXPECT_EQ(owner.size(), 0);
  EXPECT_EQ(layout[0].disps, nullptr);
  EXPECT_EQ(layout[1].disps, nullptr);
  tokens[1] = {};
  ASSERT_TRUE(owner.retain_high_snapshot(layout, 2, tokens));
  high::PrivateHighReaderBinding binding;
  layout[1].level = 3;
  EXPECT_FALSE(binding.bind_owned(std::move(owner), layout, 2));
  EXPECT_EQ(layout[0].disps, nullptr);
  EXPECT_EQ(owner.size(), 2);
}

TEST(MultiresNativeHighOwnerV02, ScopedNativeRegionalWritePreservesReaderAndCapacity)
{
  unsigned int hidden = 9;
  MDisps master[3] = {{4, 2, MEM_new_array_zeroed<float[3]>(6, "H06 master"), &hidden},
                     {4, 2, MEM_new_array_zeroed<float[3]>(4, "H06 untouched"), nullptr},
                     {4, 2, nullptr, nullptr}};
  MDisps reader[3] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr},
                     {4, 2, nullptr, nullptr}};
  ASSERT_NE(master[0].disps, nullptr);
  ASSERT_NE(master[1].disps, nullptr);
  master[0].disps[5][2] = 17.0f;
  auto *original = master[0].disps;
  auto *untouched = master[1].disps;
  high::ScopedNativeHighOwner owner, snapshot;
  ASSERT_TRUE(owner.adopt_exclusive(master, 3));
  ASSERT_TRUE(owner.share_read_only(snapshot, reader, 3));
  EXPECT_EQ(master[0].disps, original);
  EXPECT_EQ(reader[0].disps, original);
  high::ScopedNativeHighOwner::RegionalWrite tx, stale;
  ASSERT_TRUE(owner.prepare_region({0, 2}, tx));
  ASSERT_TRUE(owner.prepare_region({1}, stale));
  auto *changed = owner.staged_write(tx, 0);
  auto *sparse = owner.staged_write(tx, 2);
  ASSERT_NE(changed, nullptr);
  ASSERT_NE(sparse, nullptr);
  EXPECT_EQ(changed[5][2], 17.0f);
  changed[5][2] = 23.0f;
  sparse[0][0] = 11.0f;
  EXPECT_EQ(master[0].disps, original);
  master[1].level = 3;
  EXPECT_FALSE(owner.publish_region(tx));
  master[1].level = 2;
  ASSERT_TRUE(owner.publish_region(tx));
  EXPECT_FALSE(owner.publish_region(tx));
  EXPECT_FALSE(owner.publish_region(stale));
  EXPECT_EQ(master[0].disps[5][2], 23.0f);
  EXPECT_EQ(reader[0].disps[5][2], 17.0f);
  EXPECT_EQ(master[1].disps, untouched);
  EXPECT_EQ(reader[1].disps, untouched);
  EXPECT_EQ(reader[2].disps, nullptr);
  EXPECT_EQ(master[2].disps[0][0], 11.0f);
  EXPECT_EQ(master[0].hidden, &hidden);
  EXPECT_FALSE(snapshot.materialize());
  EXPECT_FALSE(snapshot.prepare_region({0}, tx));
  EXPECT_EQ(snapshot.staged_write(tx, 0), nullptr);
  ASSERT_TRUE(snapshot.reset());
  auto *exclusive = master[2].disps;
  ASSERT_TRUE(owner.materialize());
  EXPECT_EQ(master[2].disps, exclusive);
  EXPECT_EQ(reader[0].disps, nullptr);
  for (auto &slot : master) {
    high::legacy_release(slot);
  }
}

TEST(MultiresNativeHighOwnerV02, ScopedNativeLegacyHandoffCopiesOnlySharedPages)
{
  MDisps master[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(6, "H06 shared"), nullptr},
                     {4, 2, nullptr, nullptr}};
  MDisps reader[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::ScopedNativeHighOwner owner, snapshot;
  ASSERT_NE(master[0].disps, nullptr);
  master[0].disps[5][1] = 31.0f;
  ASSERT_TRUE(owner.adopt_exclusive(master, 2));
  ASSERT_TRUE(owner.share_read_only(snapshot, reader, 2));
  {
    high::ScopedNativeHighOwner::RegionalWrite aborted;
    ASSERT_TRUE(owner.prepare_region({0, 1}, aborted));
    auto *page = owner.staged_write(aborted, 0);
    ASSERT_NE(page, nullptr);
    page[5][1] = 99.0f;
  }
  EXPECT_EQ(master[0].disps[5][1], 31.0f);
  auto *original = reader[0].disps;
  ASSERT_TRUE(owner.materialize());
  EXPECT_NE(master[0].disps, original);
  EXPECT_EQ(MEM_allocN_len(master[0].disps), MEM_allocN_len(original));
  master[0].disps[5][1] = 47.0f;
  EXPECT_EQ(reader[0].disps[5][1], 31.0f);
  EXPECT_EQ(master[1].disps, nullptr);
  high::legacy_release(master[0]);
  EXPECT_EQ(reader[0].disps[5][1], 31.0f);
  ASSERT_TRUE(snapshot.reset());
}

TEST(MultiresNativeHighOwnerV02, ScopedNativeRejectsOverlapAndForeignTransaction)
{
  MDisps slots[3] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr},
                    {4, 2, nullptr, nullptr}};
  MDisps other[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::ScopedNativeHighOwner owner, foreign, reader;
  ASSERT_TRUE(owner.adopt_exclusive(slots, 2));
  EXPECT_FALSE(owner.share_read_only(reader, slots, 2));
  EXPECT_FALSE(owner.share_read_only(reader, slots + 1, 2));
  ASSERT_TRUE(foreign.adopt_exclusive(other, 2));
  high::ScopedNativeHighOwner::RegionalWrite tx;
  ASSERT_TRUE(owner.prepare_region({0}, tx));
  EXPECT_EQ(foreign.staged_write(tx, 0), nullptr);
  EXPECT_FALSE(foreign.publish_region(tx));
  EXPECT_FALSE(owner.prepare_region({0, 0}, tx));
  EXPECT_FALSE(owner.publish_region(tx));
  ASSERT_TRUE(owner.reset());
  ASSERT_TRUE(foreign.reset());
}

TEST(MultiresNativeHighOwnerV02, ScopedNativeReadOnlyBindingSurvivesSourceDestruction)
{
  MDisps slots[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::ScopedNativeHighOwner binding;
  {
    std::vector<SharedDisplacementPage> tokens(2);
    tokens[0] = SharedDisplacementPage::zeroed(4);
    ASSERT_NE(tokens[0].data(), nullptr);
    tokens[0].exclusive_mutable()[1][2] = 71.0f;
    tokens[1] = tokens[0];
    high::NativeHighDirectory owner(0);
    ASSERT_TRUE(owner.retain_high_snapshot(slots, 2, tokens));
    ASSERT_TRUE(binding.bind_read_only(std::move(owner), slots, 2));
  }
  EXPECT_EQ(slots[0].disps, slots[1].disps);
  EXPECT_EQ(slots[0].disps[1][2], 71.0f);
  slots[1].level = 3;
  ASSERT_TRUE(binding.reset());
  EXPECT_EQ(slots[0].disps, nullptr);
  EXPECT_EQ(slots[1].disps, nullptr);
}

TEST(MultiresNativeHighOwnerV02, ScopedNativeFiveCyclesOnlyDirtyPageDetaches)
{
  constexpr size_t count = 16;
  MDisps master[count] = {};
  MDisps reader[count] = {};
  for (size_t i = 0; i < count; ++i) {
    master[i] = {4, 2, MEM_new_array_zeroed<float[3]>(4, "H06 cycle"), nullptr};
    reader[i] = {4, 2, nullptr, nullptr};
    ASSERT_NE(master[i].disps, nullptr);
  }
  high::ScopedNativeHighOwner owner;
  ASSERT_TRUE(owner.adopt_exclusive(master, count));
  for (size_t cycle = 0; cycle < 5; ++cycle) {
    high::ScopedNativeHighOwner snapshot;
    ASSERT_TRUE(owner.share_read_only(snapshot, reader, count));
    const auto *old = reader[cycle].disps;
    high::ScopedNativeHighOwner::RegionalWrite tx;
    ASSERT_TRUE(owner.prepare_region({cycle}, tx));
    auto *page = owner.staged_write(tx, cycle);
    ASSERT_NE(page, nullptr);
    page[0][0] = float(cycle + 1);
    ASSERT_TRUE(owner.publish_region(tx));
    EXPECT_NE(master[cycle].disps, old);
    EXPECT_EQ(reader[cycle].disps[0][0], 0.0f);
    size_t unchanged = 0;
    for (size_t i = 0; i < count; ++i) {
      unchanged += size_t(master[i].disps == reader[i].disps);
    }
    EXPECT_EQ(unchanged, count - 1);
    ASSERT_TRUE(snapshot.reset());
  }
  ASSERT_TRUE(owner.materialize());
  for (size_t i = 0; i < count; ++i) {
    EXPECT_EQ(master[i].disps[0][0], i < 5 ? float(i + 1) : 0.0f);
    high::legacy_release(master[i]);
  }
}


TEST(MultiresNativeHighOwnerV02, LayerScopeRejectsIdentityDriftAndRestoresLegacy)
{
  MultiresSculptLayer layer{};
  layer.grids_num = 1;
  layer.disps = MEM_new_array_zeroed<MDisps>(1, "H07 descriptors");
  layer.disps[0] = {4, 2, MEM_new_array_zeroed<float[3]>(4, "H07 page"), nullptr};
  auto *original = layer.disps[0].disps;
  high::ScopedLayerHighOwner<MultiresSculptLayer> owner;
  layer.grids_num = 2;
  EXPECT_FALSE(owner.adopt_detached(layer));
  layer.grids_num = 1;
  ASSERT_TRUE(owner.adopt_detached(layer));
  layer.grids_num = 0;
  EXPECT_FALSE(owner.reset());
  EXPECT_FALSE(owner.materialize());
  layer.grids_num = 1;
  ASSERT_TRUE(owner.materialize());
  EXPECT_EQ(layer.disps[0].disps, original);
  high::legacy_release(layer.disps[0]);
  MEM_delete(layer.disps);
}

TEST(MultiresNativeHighOwnerV02, LayerScopeReaderSurvivesMasterRetirement)
{
  MultiresSculptLayer master{}, reader{};
  master.grids_num = reader.grids_num = 1;
  master.disps = MEM_new_array_zeroed<MDisps>(1, "H07 master descriptors");
  reader.disps = MEM_new_array_zeroed<MDisps>(1, "H07 reader descriptors");
  master.disps[0] = {4, 2, MEM_new_array_zeroed<float[3]>(4, "H07 master page"), nullptr};
  reader.disps[0] = {4, 2, nullptr, nullptr};
  master.disps[0].disps[0][0] = 42.0f;
  high::ScopedLayerHighOwner<MultiresSculptLayer> owner, snapshot;
  ASSERT_TRUE(owner.adopt_detached(master));
  EXPECT_FALSE(owner.share_detached_reader(snapshot, master));
  ASSERT_TRUE(owner.share_detached_reader(snapshot, reader));
  EXPECT_EQ(master.disps[0].disps, reader.disps[0].disps);
  ASSERT_TRUE(owner.reset());
  EXPECT_EQ(master.disps[0].disps, nullptr);
  MEM_delete(master.disps);
  master.disps = nullptr;
  EXPECT_EQ(reader.disps[0].disps[0][0], 42.0f);
  ASSERT_TRUE(snapshot.reset());
  EXPECT_EQ(reader.disps[0].disps, nullptr);
  MEM_delete(reader.disps);
}

TEST(MultiresNativeHighOwnerV02, EvaluatedReaderHandoffPreservesMaster)
{
  MDisps master[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(6, "H07 shared"), nullptr},
                     {4, 2, nullptr, nullptr}};
  MDisps reader[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  high::ScopedNativeHighOwner owner, snapshot;
  master[0].disps[5][1] = 31.0f;
  ASSERT_TRUE(owner.adopt_exclusive(master, 2));
  ASSERT_TRUE(owner.share_read_only(snapshot, reader, 2));
  EXPECT_FALSE(owner.materialize_reader());
  ASSERT_TRUE(snapshot.materialize_reader());
  EXPECT_NE(master[0].disps, reader[0].disps);
  EXPECT_EQ(MEM_allocN_len(reader[0].disps), MEM_allocN_len(master[0].disps));
  EXPECT_EQ(reader[0].disps[5][1], 31.0f);
  reader[0].disps[5][1] = 47.0f;
  EXPECT_EQ(master[0].disps[5][1], 31.0f);
  EXPECT_EQ(reader[1].disps, nullptr);
  ASSERT_TRUE(snapshot.reset());
  high::legacy_release(reader[0]);
  ASSERT_TRUE(owner.reset());
}

TEST(MultiresNativeHighOwnerV02, EvaluatedReaderHandoffMovesRetiredExclusivePage)
{
  MDisps master[1] = {{4, 2, MEM_new_array_zeroed<float[3]>(4, "H07 retired"), nullptr}};
  MDisps reader[1] = {{4, 2, nullptr, nullptr}};
  high::ScopedNativeHighOwner owner, snapshot;
  ASSERT_TRUE(owner.adopt_exclusive(master, 1));
  ASSERT_TRUE(owner.share_read_only(snapshot, reader, 1));
  auto *original = reader[0].disps;
  ASSERT_TRUE(owner.reset());
  ASSERT_TRUE(snapshot.materialize_reader());
  EXPECT_EQ(reader[0].disps, original);
  high::legacy_release(reader[0]);
}

TEST(MultiresNativeHighOwnerV02, H07StructuralMaterializationRetiresOwnerBeforeDescriptorSwap)
{
  MultiresSculptLayer master{}, reader{};
  master.grids_num = reader.grids_num = 2;
  master.disps = MEM_new_array_zeroed<MDisps>(2, "H07 structural master");
  reader.disps = MEM_new_array_zeroed<MDisps>(2, "H07 structural reader");
  master.disps[0] = {4, 2, MEM_new_array_zeroed<float[3]>(6, "H07 structural shared"), nullptr};
  master.disps[1] = {4, 2, MEM_new_array_zeroed<float[3]>(4, "H07 structural exclusive"), nullptr};
  reader.disps[0] = {4, 2, nullptr, nullptr};
  reader.disps[1] = {4, 2, nullptr, nullptr};
  master.disps[0].disps[0][0] = 13.0f;
  master.disps[1].disps[0][1] = 19.0f;
  high::ScopedLayerHighOwner<MultiresSculptLayer> owner, snapshot;
  ASSERT_TRUE(owner.adopt_detached(master));
  ASSERT_TRUE(owner.share_detached_reader(snapshot, reader));
  const auto *old_shared = reader.disps[0].disps;
  ASSERT_TRUE(owner.materialize_for_structural_write());
  ASSERT_NE(master.disps[0].disps, old_shared);
  EXPECT_EQ(master.disps[0].disps[0][0], 13.0f);
  EXPECT_EQ(reader.disps[0].disps[0][0], 13.0f);
  ASSERT_TRUE(owner.retire_before_descriptor_release());
  ASSERT_TRUE(snapshot.retire_before_descriptor_release());
  high::legacy_release(master.disps[0]);
  high::legacy_release(master.disps[1]);
  MEM_delete(master.disps);
  MEM_delete(reader.disps);
}

TEST(MultiresNativeHighOwnerV02, H07StructuralBoundaryRefusesDriftWithoutReleasingPages)
{
  MultiresSculptLayer layer{};
  layer.grids_num = 1;
  layer.disps = MEM_new_array_zeroed<MDisps>(1, "H07 structural drift");
  layer.disps[0] = {4, 2, MEM_new_array_zeroed<float[3]>(4, "H07 drift page"), nullptr};
  high::ScopedLayerHighOwner<MultiresSculptLayer> owner;
  ASSERT_TRUE(owner.adopt_detached(layer));
  const auto *owned = layer.disps[0].disps;
  layer.grids_num = 2;
  EXPECT_FALSE(owner.materialize_for_structural_write());
  EXPECT_FALSE(owner.retire_before_descriptor_release());
  layer.grids_num = 1;
  EXPECT_EQ(layer.disps[0].disps, owned);
  ASSERT_TRUE(owner.materialize_for_structural_write());
  ASSERT_TRUE(owner.retire_before_descriptor_release());
  high::legacy_release(layer.disps[0]);
  MEM_delete(layer.disps);
}

TEST(MultiresNativeHighOwnerV02, H07LayerRuntimeNativeCloneAndDestruction)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  auto *master = MEM_new<MultiresSculptLayer>("H07 runtime master");
  auto *reader = MEM_new<MultiresSculptLayer>("H07 runtime reader");
  master->level = reader->level = 1;
  master->grids_num = reader->grids_num = 1;
  master->disps = MEM_new_array_zeroed<MDisps>(1, "H07 runtime master descriptors");
  reader->disps = MEM_new_array_zeroed<MDisps>(1, "H07 runtime reader descriptors");
  master->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "H07 runtime page"), nullptr};
  reader->disps[0] = {4, 1, nullptr, nullptr};
  master->disps[0].disps[1][2] = 81.0f;
  ASSERT_TRUE(Runtime::adopt(*master));
  EXPECT_FALSE(Runtime::adopt(*master));
  ASSERT_TRUE(Runtime::share_reader(*master, *reader));
  const auto *old_page = reader->disps[0].disps;
  EXPECT_EQ(master->disps[0].disps, old_page);
  EXPECT_EQ(grid_ensure(*master, 0), nullptr);
  EXPECT_EQ(grid_ensure(*reader, 0), nullptr);

  auto *clone = clone_detached(*master);
  EXPECT_FALSE(Runtime::attached(*clone));
  EXPECT_NE(clone->disps[0].disps, old_page);
  EXPECT_EQ(clone->disps[0].disps[1][2], 81.0f);
  destroy_detached(*master);
  EXPECT_EQ(reader->disps[0].disps, old_page);
  EXPECT_EQ(reader->disps[0].disps[1][2], 81.0f);
  ASSERT_TRUE(Runtime::materialize(*reader));
  EXPECT_FALSE(Runtime::attached(*reader));
  EXPECT_EQ(reader->disps[0].disps, old_page);
  reader->disps[0].disps[1][2] = 82.0f;
  EXPECT_EQ(clone->disps[0].disps[1][2], 81.0f);
  destroy_detached(*reader);
  destroy_detached(*clone);
}

TEST(MultiresNativeHighOwnerV02, H07LayerRuntimeBindingRetiresWithNativeClear)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresModifierData stack{};
  auto *layer = MEM_new<MultiresSculptLayer>("H07 runtime private layer");
  layer->level = 1;
  layer->grids_num = 1;
  layer->disps = MEM_new_array_zeroed<MDisps>(1, "H07 runtime private descriptors");
  layer->disps[0] = {4, 1, nullptr, nullptr};
  std::vector<SharedDisplacementPage> tokens(1);
  tokens[0] = SharedDisplacementPage::zeroed(4);
  ASSERT_NE(tokens[0].data(), nullptr);
  tokens[0].exclusive_mutable()[2][0] = 73.0f;
  high::NativeHighDirectory directory(0);
  ASSERT_TRUE(directory.retain_high_snapshot(layer->disps, 1, tokens));
  ASSERT_TRUE(Runtime::bind_reader(*layer, std::move(directory)));
  BLI_addtail(&stack.sculpt_layers, layer);
  EXPECT_EQ(layer->disps[0].disps, tokens[0].data());
  clear(stack);
  EXPECT_TRUE(stack.sculpt_layers.is_empty());
  EXPECT_EQ(tokens[0].data()[2][0], 73.0f);
}

TEST(MultiresNativeHighOwnerV02, H07AttachedRegionPreservesOtherPagesAndAbandonsStaging)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer master{}, reader{};
  master.grids_num = reader.grids_num = 3;
  master.disps = MEM_new_array_zeroed<MDisps>(3, "H07 regional master");
  reader.disps = MEM_new_array_zeroed<MDisps>(3, "H07 regional reader");
  for (int i = 0; i < 3; ++i) {
    master.disps[i] = {4, 1, i == 2 ? nullptr :
      MEM_new_array_zeroed<float[3]>(4, "H07 regional page"), nullptr};
    reader.disps[i] = {4, 1, nullptr, nullptr};
  }
  master.disps[0].disps[0][0] = 17.0f;
  master.disps[0].disps[1][1] = 19.0f;
  ASSERT_TRUE(Runtime::adopt(master));
  ASSERT_TRUE(Runtime::share_reader(master, reader));
  {
    Runtime::RegionalWrite abandoned;
    ASSERT_TRUE(Runtime::prepare_region(master, {0, 2}, abandoned));
    auto *p = Runtime::staged_write(master, abandoned, 0);
    ASSERT_NE(p, nullptr);
    p[0][0] = 91.0f;
    ASSERT_NE(Runtime::staged_write(master, abandoned, 2), nullptr);
  }
  EXPECT_EQ(master.disps[0].disps, reader.disps[0].disps);
  EXPECT_EQ(master.disps[0].disps[0][0], 17.0f);
  EXPECT_EQ(master.disps[2].disps, nullptr);
  Runtime::RegionalWrite write;
  EXPECT_FALSE(Runtime::prepare_region(reader, {0}, write));
  ASSERT_TRUE(Runtime::prepare_region(master, {0, 2}, write));
  auto *dirty = Runtime::staged_write(master, write, 0);
  auto *sparse = Runtime::staged_write(master, write, 2);
  ASSERT_NE(dirty, nullptr);
  ASSERT_NE(sparse, nullptr);
  dirty[0][0] = 81.0f;
  sparse[3][2] = 61.0f;
  ASSERT_TRUE(Runtime::publish_region(master, write));
  EXPECT_NE(master.disps[0].disps, reader.disps[0].disps);
  EXPECT_EQ(master.disps[0].disps[1][1], 19.0f);
  EXPECT_EQ(reader.disps[0].disps[0][0], 17.0f);
  EXPECT_EQ(master.disps[1].disps, reader.disps[1].disps);
  EXPECT_EQ(reader.disps[2].disps, nullptr);
  EXPECT_EQ(master.disps[2].disps[3][2], 61.0f);
  ASSERT_TRUE(Runtime::retire(master));
  ASSERT_TRUE(Runtime::retire(reader));
  MEM_delete(master.disps);
  MEM_delete(reader.disps);
}

TEST(MultiresNativeHighOwnerV02, H07LegacyStructuralRefusalPrecedesStackMutation)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  for (const bool managed_first : {false, true}) {
    MultiresModifierData stack{};
    stack.totlvl = 1;
    auto *legacy = MEM_new<MultiresSculptLayer>("H07 legacy layer");
    auto *managed = MEM_new<MultiresSculptLayer>("H07 managed layer");
    for (auto *layer : {legacy, managed}) {
      layer->level = 1;
      layer->grids_num = 1;
      layer->strength = 1.0f;
      layer->flag = MULTIRES_SCULPT_LAYER_VISIBLE;
      layer->disps = MEM_new_array_zeroed<MDisps>(1, "H07 structural descriptors");
      layer->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "H07 structural page"), nullptr};
    }
    legacy->disps[0].disps[0][0] = 4.0f;
    managed->disps[0].disps[0][0] = 9.0f;
    BLI_addtail(&stack.sculpt_layers, managed_first ? managed : legacy);
    BLI_addtail(&stack.sculpt_layers, managed_first ? legacy : managed);
    ASSERT_TRUE(Runtime::adopt(*managed));
    const auto *legacy_page = legacy->disps[0].disps;
    const auto *managed_page = managed->disps[0].disps;
    const auto *legacy_directory = legacy->disps;
    const auto *managed_directory = managed->disps;

    EXPECT_FALSE(Runtime::legacy_stack_write_allowed(stack.sculpt_layers));
    EXPECT_FALSE(resample_all(stack, 2, 1));
    const int identity[] = {0};
    EXPECT_FALSE(remap_surviving_corners(stack, 1, Span<int>(identity, 1)));
    EXPECT_FALSE(merge_down(stack));
    EXPECT_EQ(stack.sculpt_layers.count(), 2);
    EXPECT_EQ(legacy->level, 1);
    EXPECT_EQ(managed->level, 1);
    EXPECT_EQ(legacy->disps, legacy_directory);
    EXPECT_EQ(managed->disps, managed_directory);
    EXPECT_EQ(legacy->disps[0].disps, legacy_page);
    EXPECT_EQ(managed->disps[0].disps, managed_page);
    EXPECT_EQ(legacy->disps[0].disps[0][0], 4.0f);
    EXPECT_EQ(managed->disps[0].disps[0][0], 9.0f);
    EXPECT_TRUE(Runtime::attached(*managed));

    ASSERT_TRUE(Runtime::materialize(*managed));
    EXPECT_TRUE(Runtime::legacy_stack_write_allowed(stack.sculpt_layers));
    ASSERT_TRUE(resample_all(stack, 2, 1));
    EXPECT_EQ(legacy->level, 2);
    EXPECT_EQ(managed->level, 2);
    EXPECT_EQ(legacy->disps[0].disps[0][0], 4.0f);
    EXPECT_EQ(managed->disps[0].disps[0][0], 9.0f);
    clear(stack);
  }
}

TEST(MultiresNativeHighOwnerV02, H07StackStructuralHandoffCopiesOnlySharedPages)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer a{}, b{}, reader{};
  for (auto *layer : {&a, &b, &reader}) {
    layer->level = 1;
    layer->grids_num = 2;
    layer->disps = MEM_new_array_zeroed<MDisps>(2, "H07 stack handoff descriptors");
    for (int i = 0; i < 2; ++i) {
      layer->disps[i] = {4, 1, nullptr, nullptr};
    }
  }
  a.disps[0].disps = MEM_new_array_zeroed<float[3]>(6, "H07 shared capacity");
  b.disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H07 exclusive page");
  a.disps[0].disps[0][0] = 11.0f;
  a.disps[0].disps[5][2] = 22.0f;
  b.disps[0].disps[0][0] = 33.0f;
  ASSERT_TRUE(Runtime::adopt(a));
  ASSERT_TRUE(Runtime::adopt(b));
  ASSERT_TRUE(Runtime::share_reader(a, reader));
  const auto *old_shared = a.disps[0].disps;
  const auto *old_exclusive = b.disps[0].disps;
  const size_t extent = MEM_allocN_len(old_shared);

  size_t copied = 123;
  EXPECT_FALSE(Runtime::materialize_writable_stack({&a, &b}, extent - 1, copied));
  EXPECT_EQ(copied, 123u);
  EXPECT_EQ(a.disps[0].disps, old_shared);
  EXPECT_EQ(b.disps[0].disps, old_exclusive);
  EXPECT_FALSE(Runtime::materialize_writable_stack({&a, &a}, extent, copied));
  EXPECT_FALSE(Runtime::materialize_writable_stack({&a, &b, &reader}, extent, copied));
  EXPECT_TRUE(Runtime::attached(a));
  EXPECT_TRUE(Runtime::attached(b));
  EXPECT_EQ(a.disps[0].disps, old_shared);
  EXPECT_EQ(b.disps[0].disps, old_exclusive);

  ASSERT_TRUE(Runtime::materialize_writable_stack({&a, &b}, extent, copied));
  EXPECT_EQ(copied, extent);
  EXPECT_FALSE(Runtime::attached(a));
  EXPECT_FALSE(Runtime::attached(b));
  EXPECT_TRUE(Runtime::attached(reader));
  EXPECT_NE(a.disps[0].disps, old_shared);
  EXPECT_EQ(b.disps[0].disps, old_exclusive);
  EXPECT_EQ(a.disps[0].disps[5][2], 22.0f);
  EXPECT_EQ(MEM_allocN_len(a.disps[0].disps), extent);
  EXPECT_EQ(a.disps[1].disps, nullptr);
  EXPECT_EQ(b.disps[1].disps, nullptr);
  a.disps[0].disps[0][0] = 44.0f;
  EXPECT_EQ(reader.disps[0].disps, old_shared);
  EXPECT_EQ(reader.disps[0].disps[0][0], 11.0f);
  ASSERT_TRUE(Runtime::retire(reader));
  for (auto *layer : {&a, &b}) {
    high::legacy_release(layer->disps[0]);
  }
  for (auto *layer : {&a, &b, &reader}) {
    MEM_delete(layer->disps);
  }
}

TEST(MultiresNativeHighOwnerV02, H07StackStructuralHandoffRejectsLastLayerDrift)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer a{}, b{};
  for (auto *layer : {&a, &b}) {
    layer->level = 1;
    layer->grids_num = 1;
    layer->disps = MEM_new_array_zeroed<MDisps>(1, "H07 drift descriptors");
    layer->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "H07 drift page"), nullptr};
    ASSERT_TRUE(Runtime::adopt(*layer));
  }
  const auto *first = a.disps[0].disps;
  const auto *last = b.disps[0].disps;
  b.disps[0].level = 2;
  size_t copied = 99;
  EXPECT_FALSE(Runtime::materialize_writable_stack({&a, &b}, 0, copied));
  EXPECT_FALSE(Runtime::materialize_writable_stack({&b, &a}, 0, copied));
  EXPECT_EQ(copied, 99u);
  EXPECT_TRUE(Runtime::attached(a));
  EXPECT_TRUE(Runtime::attached(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  b.disps[0].level = 1;
  ASSERT_TRUE(Runtime::materialize_writable_stack({&a, &b}, 0, copied));
  EXPECT_EQ(copied, 0u);
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  for (auto *layer : {&a, &b}) {
    high::legacy_release(layer->disps[0]);
    MEM_delete(layer->disps);
  }
}

TEST(MultiresNativeHighOwnerV02, H07StructuralHandoffRejectsNewReaderAndStaleRegion)
{
  MDisps master{4, 1, MEM_new_array_zeroed<float[3]>(4, "H07 staged master"), nullptr};
  MDisps reader{4, 1, nullptr, nullptr};
  high::ScopedNativeHighOwner owner, snapshot;
  ASSERT_TRUE(owner.adopt_exclusive(&master, 1));
  high::ScopedNativeHighOwner::StructuralHandoff staged;
  size_t bytes = 99;
  ASSERT_TRUE(owner.prepare_structural_handoff(0, bytes, staged));
  EXPECT_EQ(bytes, 0u);
  ASSERT_TRUE(owner.share_read_only(snapshot, &reader, 1));
  EXPECT_FALSE(owner.can_commit_structural_handoff(staged));
  ASSERT_TRUE(snapshot.reset());
  EXPECT_TRUE(owner.can_commit_structural_handoff(staged));

  high::ScopedNativeHighOwner::RegionalWrite region;
  ASSERT_TRUE(owner.prepare_region({0}, region));
  auto *page = owner.staged_write(region, 0);
  ASSERT_NE(page, nullptr);
  page[0][0] = 51.0f;
  ASSERT_TRUE(owner.publish_region(region));
  EXPECT_FALSE(owner.can_commit_structural_handoff(staged));
  ASSERT_TRUE(owner.prepare_structural_handoff(0, bytes, staged));
  ASSERT_TRUE(owner.can_commit_structural_handoff(staged));
  const auto *old_page = master.disps;
  owner.commit_structural_handoff_prevalidated(staged);
  EXPECT_EQ(master.disps, old_page);
  EXPECT_EQ(master.disps[0][0], 51.0f);
  high::legacy_release(master);
}

TEST(MultiresNativeHighOwnerV02, H07DetachedStackHandoffEnablesRemapResampleAndMerge)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresModifierData stack{};
  stack.totlvl = 1;
  auto *a = MEM_new<MultiresSculptLayer>("H07 first layer");
  auto *b = MEM_new<MultiresSculptLayer>("H07 second layer");
  auto *reader = MEM_new<MultiresSculptLayer>("H07 detached reader");
  for (auto *layer : {a, b, reader}) {
    layer->level = 1;
    layer->grids_num = 2;
    layer->strength = 1.0f;
    layer->flag = MULTIRES_SCULPT_LAYER_VISIBLE;
    layer->disps = MEM_new_array_zeroed<MDisps>(2, "H07 detached directories");
    for (int i = 0; i < 2; ++i) {
      layer->disps[i] = {4, 1, nullptr, nullptr};
    }
  }
  a->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H07 first page");
  b->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H07 second page");
  a->disps[0].disps[0][0] = 4.0f;
  b->disps[0].disps[0][0] = 9.0f;
  BLI_addtail(&stack.sculpt_layers, a);
  BLI_addtail(&stack.sculpt_layers, b);
  ASSERT_TRUE(Runtime::adopt(*a));
  ASSERT_TRUE(Runtime::adopt(*b));
  ASSERT_TRUE(Runtime::share_reader(*a, *reader));
  const auto *reader_page = reader->disps[0].disps;
  const auto *exclusive_page = b->disps[0].disps;
  const size_t budget = MEM_allocN_len(reader_page);
  size_t copied = 0;
  ASSERT_TRUE(Runtime::materialize_writable_stack({a, b}, budget, copied));
  EXPECT_EQ(copied, budget);
  EXPECT_EQ(b->disps[0].disps, exclusive_page);
  EXPECT_NE(a->disps[0].disps, reader_page);

  const int reversed[] = {1, 0};
  ASSERT_TRUE(remap_surviving_corners(stack, 2, Span<int>(reversed, 2)));
  EXPECT_EQ(a->disps[0].disps, nullptr);
  EXPECT_EQ(b->disps[0].disps, nullptr);
  EXPECT_EQ(b->disps[1].disps, exclusive_page);
  ASSERT_TRUE(resample_all(stack, 2, 2));
  stack.totlvl = 2;
  EXPECT_EQ(a->level, 2);
  EXPECT_EQ(b->level, 2);
  EXPECT_EQ(a->disps[0].disps, nullptr);
  EXPECT_EQ(b->disps[0].disps, nullptr);
  ASSERT_TRUE(merge_down(stack));
  ASSERT_EQ(stack.sculpt_layers.count(), 1);
  auto *merged = active(stack);
  ASSERT_NE(merged, nullptr);
  EXPECT_EQ(merged->disps[0].disps, nullptr);
  EXPECT_EQ(merged->disps[1].disps[0][0], 13.0f);
  EXPECT_EQ(reader->disps[0].disps, reader_page);
  EXPECT_EQ(reader->disps[0].disps[0][0], 4.0f);
  clear(stack);
  EXPECT_EQ(reader->disps[0].disps[0][0], 4.0f);
  destroy_detached(*reader);
}

TEST(MultiresNativeHighOwnerV02, H08DetachedImmutableReaderRetainsHighAfterSourceRelease)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  auto *master = MEM_new<MultiresSculptLayer>("H08 source");
  master->level = 1;
  master->grids_num = 2;
  master->strength = 0.75f;
  master->flag = MULTIRES_SCULPT_LAYER_VISIBLE;
  master->sculpt_uid = 17;
  master->disps = MEM_new_array_zeroed<MDisps>(2, "H08 source descriptors");
  master->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "H08 source page"), nullptr};
  master->disps[1] = {4, 1, nullptr, nullptr};
  master->disps[0].disps[1][2] = 17.0f;
  EXPECT_EQ(clone_detached_high_reader(*master), nullptr);
  ASSERT_TRUE(Runtime::adopt(*master));
  auto *reader = clone_detached_high_reader(*master);
  ASSERT_NE(reader, nullptr);
  EXPECT_TRUE(Runtime::valid_binding(*reader));
  EXPECT_NE(reader->disps, master->disps);
  EXPECT_EQ(reader->disps[0].disps, master->disps[0].disps);
  EXPECT_EQ(reader->strength, 0.75f);
  EXPECT_EQ(reader->sculpt_uid, 17);
  EXPECT_EQ(reader->disps[1].disps, nullptr);
  EXPECT_EQ(grid_ensure(*reader, 0), nullptr);
  Runtime::RegionalWrite region;
  ASSERT_TRUE(Runtime::prepare_region(*master, {0}, region));
  auto *page = Runtime::staged_write(*master, region, 0);
  ASSERT_NE(page, nullptr);
  page[1][2] = 21.0f;
  ASSERT_TRUE(Runtime::publish_region(*master, region));
  EXPECT_NE(reader->disps[0].disps, master->disps[0].disps);
  EXPECT_EQ(master->disps[0].disps[1][2], 21.0f);
  destroy_detached(*master);
  EXPECT_TRUE(Runtime::valid_binding(*reader));
  EXPECT_EQ(reader->disps[0].disps[1][2], 17.0f);
  destroy_detached(*reader);
}

TEST(MultiresNativeHighOwnerV02, FinalB05AbandonedRegionalWritePreservesMaster)
{
  MDisps master[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(4, "B05 master"), nullptr},
                     {4, 2, nullptr, nullptr}};
  master[0].disps[0][0] = 13.0f;
  auto *original = master[0].disps;
  high::ScopedNativeHighOwner owner;
  ASSERT_TRUE(owner.adopt_exclusive(master, 2));
  {
    high::ScopedNativeHighOwner::RegionalWrite tx;
    ASSERT_TRUE(owner.prepare_region({0, 1}, tx));
    auto *changed = owner.staged_write(tx, 0);
    auto *sparse = owner.staged_write(tx, 1);
    ASSERT_NE(changed, nullptr);
    ASSERT_NE(sparse, nullptr);
    changed[0][0] = 99.0f;
    sparse[0][0] = 42.0f;
    // Abandon the staged transaction without publishing.
  }
  EXPECT_EQ(master[0].disps, original);
  EXPECT_EQ(master[0].disps[0][0], 13.0f);
  EXPECT_EQ(master[1].disps, nullptr);
  ASSERT_TRUE(owner.materialize());
  high::legacy_release(master[0]);
}

TEST(MultiresNativeHighOwnerV02, FinalB04ConsecutiveRegionalWritesRetainSnapshot)
{
  MDisps master[2] = {{4, 2, MEM_new_array_zeroed<float[3]>(4, "B04 changed"), nullptr},
                     {4, 2, MEM_new_array_zeroed<float[3]>(4, "B04 untouched"), nullptr}};
  MDisps reader[2] = {{4, 2, nullptr, nullptr}, {4, 2, nullptr, nullptr}};
  master[0].disps[0][0] = 11.0f;
  auto *original = master[0].disps;
  auto *untouched = master[1].disps;
  high::ScopedNativeHighOwner owner, snapshot;
  ASSERT_TRUE(owner.adopt_exclusive(master, 2));
  ASSERT_TRUE(owner.share_read_only(snapshot, reader, 2));
  for (int step = 0; step < 2; ++step) {
    high::ScopedNativeHighOwner::RegionalWrite tx;
    ASSERT_TRUE(owner.prepare_region({0}, tx));
    auto *staged = owner.staged_write(tx, 0);
    ASSERT_NE(staged, nullptr);
    staged[0][0] = 20.0f + step;
    auto *previous = master[0].disps;
    master[1].level = 3;
    EXPECT_FALSE(owner.publish_region(tx));
    master[1].level = 2;
    EXPECT_EQ(master[0].disps, previous);
    ASSERT_TRUE(owner.publish_region(tx));
    EXPECT_EQ(master[0].disps[0][0], 20.0f + step);
    EXPECT_EQ(reader[0].disps, original);
    EXPECT_EQ(reader[0].disps[0][0], 11.0f);
    EXPECT_EQ(master[1].disps, untouched);
    EXPECT_EQ(reader[1].disps, untouched);
  }
  ASSERT_TRUE(snapshot.reset());
  EXPECT_EQ(reader[0].disps, nullptr);
  ASSERT_TRUE(owner.materialize());
  for (auto &slot : master) {
    high::legacy_release(slot);
  }
}

TEST(MultiresNativeHighOwnerV02, FinalA04ReaderRetirementPreservesMaster)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer master{}, reader{};
  for (auto *layer : {&master, &reader}) {
    layer->level = 1;
    layer->grids_num = 1;
    layer->disps = MEM_new_array_zeroed<MDisps>(1, "FINAL-A04 descriptors");
    layer->disps[0] = {4, 1, nullptr, nullptr};
  }
  master.disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "FINAL-A04 page");
  master.disps[0].disps[0][0] = 17.0f;
  auto *page = master.disps[0].disps;
  ASSERT_TRUE(Runtime::ensure_writable_master(master));
  ASSERT_TRUE(Runtime::share_reader(master, reader));
  ASSERT_TRUE(Runtime::retire(reader));
  EXPECT_FALSE(Runtime::attached(reader));
  EXPECT_EQ(reader.disps[0].disps, nullptr);
  EXPECT_TRUE(Runtime::retire(reader));
  MEM_delete(reader.disps);
  EXPECT_TRUE(Runtime::valid_binding(master));
  EXPECT_EQ(master.disps[0].disps, page);
  EXPECT_EQ(master.disps[0].disps[0][0], 17.0f);
  EXPECT_TRUE(Runtime::retire(master));
  EXPECT_TRUE(Runtime::retire(master));
  high::legacy_release(master.disps[0]);
  MEM_delete(master.disps);
}

TEST(MultiresNativeHighOwnerV02, FinalC02PayloadExchangeRetainsMasterLifetime)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresModifierData live{}, candidate{};
  auto *master = MEM_new<MultiresSculptLayer>("FINAL-C02 master");
  MultiresSculptLayer reader{};
  for (auto *layer : {master, &reader}) {
    layer->level = 1;
    layer->grids_num = 1;
    layer->disps = MEM_new_array_zeroed<MDisps>(1, "FINAL-C02 descriptors");
    layer->disps[0] = {4, 1, nullptr, nullptr};
  }
  master->disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "FINAL-C02 page");
  master->disps[0].disps[0][1] = 37.0f;
  BLI_addtail(&live.sculpt_layers, master);
  ASSERT_TRUE(Runtime::ensure_writable_master(*master));
  ASSERT_TRUE(Runtime::share_reader(*master, reader));
  auto *binding = master->high_owner_runtime;
  auto *page = master->disps[0].disps;
  for (int cycle = 0; cycle < 2; ++cycle) {
    multires_layer_residual::exchange_separate_companion_payload(live, candidate);
    EXPECT_EQ(live.sculpt_layers.first, nullptr);
    EXPECT_EQ(candidate.sculpt_layers.first, master);
    EXPECT_EQ(master->high_owner_runtime, binding);
    EXPECT_TRUE(Runtime::writable_binding(*master));
    EXPECT_EQ(master->disps[0].disps, page);
    if (cycle == 0) {
      multires_layer_residual::exchange_separate_companion_payload(live, candidate);
      EXPECT_EQ(live.sculpt_layers.first, master);
      EXPECT_EQ(candidate.sculpt_layers.first, nullptr);
      EXPECT_TRUE(Runtime::writable_binding(*master));
    }
  }
  clear(candidate);
  EXPECT_EQ(reader.disps[0].disps, page);
  EXPECT_EQ(reader.disps[0].disps[0][1], 37.0f);
  EXPECT_TRUE(Runtime::retire(reader));
  MEM_delete(reader.disps);
}

TEST(MultiresNativeHighOwnerV02, FinalA01MasterAdmissionIsIdempotentAndRejectsReader)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer master{}, reader{};
  for (auto *layer : {&master, &reader}) {
    layer->level = 1;
    layer->grids_num = 2;
    layer->disps = MEM_new_array_zeroed<MDisps>(2, "FINAL-A01 descriptors");
    for (int i = 0; i < 2; ++i) {
      layer->disps[i] = {4, 1, nullptr, nullptr};
    }
  }
  master.disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "FINAL-A01 page");
  master.disps[0].disps[0][1] = 31.0f;
  auto *page = master.disps[0].disps;
  ASSERT_TRUE(Runtime::ensure_writable_master(master));
  auto *binding = master.high_owner_runtime;
  EXPECT_TRUE(Runtime::ensure_writable_master(master));
  EXPECT_EQ(master.high_owner_runtime, binding);
  EXPECT_EQ(master.disps[0].disps, page);
  ASSERT_TRUE(Runtime::share_reader(master, reader));
  EXPECT_FALSE(Runtime::ensure_writable_master(reader));
  EXPECT_TRUE(Runtime::valid_binding(reader));
  EXPECT_EQ(reader.disps[0].disps, page);
  EXPECT_TRUE(Runtime::retire(master));
  high::legacy_release(master.disps[0]);
  MEM_delete(master.disps);
  EXPECT_EQ(reader.disps[0].disps[0][1], 31.0f);
  EXPECT_TRUE(Runtime::retire(reader));
  MEM_delete(reader.disps);
}

TEST(MultiresNativeHighOwnerV02, H09ImmutableReaderCanShareAnotherDetachedReader)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer source{}, first{}, second{};
  for (auto *layer : {&source, &first, &second}) {
    layer->level = 1;
    layer->grids_num = 2;
    layer->disps = MEM_new_array_zeroed<MDisps>(2, "H09 immutable chain descriptors");
    for (int i = 0; i < 2; ++i) {
      layer->disps[i] = {4, 1, nullptr, nullptr};
    }
  }
  source.disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H09 shared page");
  source.disps[0].disps[0][1] = 29.0f;
  ASSERT_TRUE(Runtime::adopt(source));
  ASSERT_TRUE(Runtime::share_reader(source, first));
  ASSERT_TRUE(Runtime::share_reader(first, second));
  EXPECT_TRUE(Runtime::valid_binding(second));
  EXPECT_FALSE(Runtime::share_reader(first, second));
  EXPECT_EQ(first.disps[0].disps, second.disps[0].disps);
  EXPECT_EQ(second.disps[0].disps[0][1], 29.0f);
  EXPECT_EQ(second.disps[1].disps, nullptr);
  Runtime::RegionalWrite tx;
  EXPECT_FALSE(Runtime::prepare_region(first, {0}, tx));
  EXPECT_FALSE(Runtime::prepare_region(second, {0}, tx));
  EXPECT_TRUE(Runtime::retire(source));
  high::legacy_release(source.disps[0]);
  EXPECT_EQ(second.disps[0].disps[0][1], 29.0f);
  EXPECT_TRUE(Runtime::retire(first));
  EXPECT_EQ(second.disps[0].disps[0][1], 29.0f);
  EXPECT_TRUE(Runtime::retire(second));
  for (auto *layer : {&source, &first, &second}) {
    MEM_delete(layer->disps);
  }
}

TEST(MultiresNativeHighOwnerV02, H08ForeignRuntimeSlotRefusesAllTransitions)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer a{}, b{}, reader{};
  for (auto *layer : {&a, &b, &reader}) {
    layer->level = 1;
    layer->grids_num = 1;
    layer->disps = MEM_new_array_zeroed<MDisps>(1, "H08 identity descriptors");
    layer->disps[0] = {4, 1, nullptr, nullptr};
  }
  a.disps[0].disps = MEM_new_array_zeroed<float[3]>(4, "H08 identity page");
  ASSERT_TRUE(Runtime::adopt(a));
  b.high_owner_runtime = a.high_owner_runtime;
  EXPECT_FALSE(Runtime::valid_binding(b));
  EXPECT_FALSE(Runtime::share_reader(b, reader));
  EXPECT_EQ(clone_detached_high_reader(b), nullptr);
  Runtime::RegionalWrite region;
  EXPECT_FALSE(Runtime::prepare_region(b, {0}, region));
  EXPECT_EQ(Runtime::staged_write(b, region, 0), nullptr);
  EXPECT_FALSE(Runtime::publish_region(b, region));
  EXPECT_FALSE(Runtime::materialize(b));
  EXPECT_FALSE(Runtime::retire(b));
  EXPECT_TRUE(Runtime::valid_binding(a));
  b.high_owner_runtime = nullptr;
  ASSERT_TRUE(Runtime::retire(a));
  for (auto *layer : {&a, &b, &reader}) {
    MEM_delete(layer->disps);
  }
}


// C02.5: independent legacy allocations, including sparse slots.
class C025Stack : public testing::Test {
 protected:
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresSculptLayer a{}, b{};
  void SetUp() override
  {
    for (auto *layer : {&a, &b}) {
      layer->level = 1;
      layer->grids_num = 2;
      layer->strength = 0.75f;
      layer->disps = MEM_new_array_zeroed<MDisps>(2, "C025 directory");
      layer->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "C025 page"), nullptr};
      layer->disps[1] = {4, 1, nullptr, nullptr};
      layer->disps[0].disps[0][1] = 17.0f;
    }
  }
  void TearDown() override
  {
    for (auto *layer : {&a, &b}) {
      if (!Runtime::retire(*layer)) {
        ADD_FAILURE();
        continue;
      }
      for (int i = 0; i < layer->grids_num; ++i) {
        high::legacy_release(layer->disps[i]);
      }
      MEM_delete(layer->disps);
    }
  }
  bool adopt() { return Runtime::adopt_writable_stack({&a, &b}); }
};

TEST_F(C025Stack, T01MultipleLayers)
{
  ASSERT_TRUE(adopt());
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
  EXPECT_TRUE(adopt());
}
TEST_F(C025Stack, T02DuplicateLayer)
{
  EXPECT_FALSE(Runtime::adopt_writable_stack({&a, &a}));
  EXPECT_FALSE(Runtime::attached(a));
}
TEST_F(C025Stack, T03DuplicatePage)
{
  auto *saved = b.disps[0].disps;
  b.disps[0].disps = a.disps[0].disps;
  EXPECT_FALSE(adopt());
  b.disps[0].disps = saved;
  EXPECT_FALSE(Runtime::attached(a));
  EXPECT_FALSE(Runtime::attached(b));
}
TEST_F(C025Stack, T04OverlappingDirectory)
{
  auto *saved = b.disps;
  b.disps = a.disps + 1;
  EXPECT_FALSE(adopt());
  b.disps = saved;
  EXPECT_FALSE(Runtime::attached(a));
}
TEST_F(C025Stack, T05PreparationFailure)
{
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  EXPECT_FALSE(Runtime::adopt_writable_stack({&a, &b}, 1));
  EXPECT_FALSE(Runtime::attached(a));
  EXPECT_FALSE(Runtime::attached(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  EXPECT_EQ(first[0][1], 17.0f);
  EXPECT_EQ(last[0][1], 17.0f);
  EXPECT_TRUE(adopt());
}
TEST_F(C025Stack, T06Addresses)
{
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  ASSERT_TRUE(adopt());
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
}
TEST_F(C025Stack, T07Bitwise)
{
  unsigned char first[sizeof(float[3]) * 4], last[sizeof(float[3]) * 4];
  std::memcpy(first, a.disps[0].disps, sizeof(first));
  std::memcpy(last, b.disps[0].disps, sizeof(last));
  ASSERT_TRUE(adopt());
  EXPECT_EQ(std::memcmp(first, a.disps[0].disps, sizeof(first)), 0);
  EXPECT_EQ(std::memcmp(last, b.disps[0].disps, sizeof(last)), 0);
}
TEST_F(C025Stack, T08Sparse)
{
  ASSERT_TRUE(adopt());
  EXPECT_EQ(a.disps[1].disps, nullptr);
  EXPECT_EQ(b.disps[1].disps, nullptr);
}
TEST_F(C025Stack, T09HiddenMetadata)
{
  auto *hidden = MEM_new_array_zeroed<std::remove_reference_t<decltype(*a.disps[0].hidden)>>(1, "C025 hidden");
  a.disps[0].hidden = hidden;
  EXPECT_TRUE(adopt());
  EXPECT_EQ(a.disps[0].hidden, hidden);
  EXPECT_EQ(a.disps[0].level, 1);
  EXPECT_EQ(a.disps[0].totdisp, 4);
  EXPECT_EQ(a.strength, 0.75f);
  a.disps[0].hidden = nullptr;
  MEM_delete(hidden);
}
TEST_F(C025Stack, T10ReaderRefused)
{
  ASSERT_TRUE(Runtime::adopt(a));
  high::legacy_release(b.disps[0]);
  ASSERT_TRUE(Runtime::share_reader(a, b));
  EXPECT_FALSE(adopt());
  EXPECT_FALSE(Runtime::writable_binding(b));
  EXPECT_TRUE(Runtime::valid_binding(b));
}
TEST_F(C025Stack, T11LegacyReturn)
{
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  ASSERT_TRUE(adopt());
  size_t bytes = 99;
  ASSERT_TRUE(Runtime::materialize_writable_stack({&a, &b}, 0, bytes));
  EXPECT_EQ(bytes, 0u);
  EXPECT_FALSE(Runtime::attached(a));
  EXPECT_FALSE(Runtime::attached(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
}
TEST_F(C025Stack, T12Retirement)
{
  ASSERT_TRUE(adopt());
  for (auto *layer : {&a, &b}) {
    EXPECT_TRUE(Runtime::retire(*layer));
    EXPECT_TRUE(Runtime::retire(*layer));
    EXPECT_EQ(layer->disps[0].disps, nullptr);
  }
}


TEST_F(C025Stack, P02F2SparseOrderedPartitionRollback)
{
  ASSERT_TRUE(adopt());
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  ASSERT_TRUE(Runtime::probe_detached_partition_stack({&a, &b}, {1}, {0}));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  EXPECT_EQ(a.disps[1].disps, nullptr);
  EXPECT_EQ(b.disps[1].disps, nullptr);
  EXPECT_EQ(first[0][1], 17.0f);
  EXPECT_EQ(last[0][1], 17.0f);
}

TEST_F(C025Stack, P02F2PartialAdoptionFaultRollback)
{
  ASSERT_TRUE(adopt());
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  ASSERT_TRUE(Runtime::probe_detached_partition_stack({&a, &b}, {0}, {1}, 2));
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  EXPECT_FALSE(Runtime::probe_detached_partition_stack({&a, &b}, {0}, {1}, 3));
}

TEST_F(C025Stack, P02F2RejectInvalidPartition)
{
  ASSERT_TRUE(adopt());
  EXPECT_FALSE(Runtime::probe_detached_partition_stack({&a, &b}, {0}, {0}));
  EXPECT_FALSE(Runtime::probe_detached_partition_stack({&a, &b}, {0}, {2}));
  EXPECT_FALSE(Runtime::probe_detached_partition_stack({&a, &a}, {0}, {1}));
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
}


TEST_F(C025Stack, P02F2SnapshotSurvivesPartitionRollback)
{
  ASSERT_TRUE(adopt());
  auto *snapshot = clone_detached_high_reader(a);
  ASSERT_NE(snapshot, nullptr);
  auto *page = a.disps[0].disps;
  unsigned char bytes[4 * sizeof(float[3])];
  std::memcpy(bytes, page, sizeof(bytes));
  EXPECT_TRUE(Runtime::probe_detached_partition_stack({&a, &b}, {0}, {1}));
  EXPECT_TRUE(Runtime::probe_detached_partition_stack({&a, &b}, {1}, {0}, 2));
  EXPECT_TRUE(Runtime::valid_binding(*snapshot));
  EXPECT_EQ(snapshot->disps[0].disps, page);
  EXPECT_EQ(a.disps[0].disps, page);
  EXPECT_EQ(std::memcmp(bytes, page, sizeof(bytes)), 0);
  destroy_detached(*snapshot);
}

TEST(MultiresNativeHighOwnerV02, P02F2TenLayerRollback)
{
  using Runtime = high::LayerHighRuntime<MultiresSculptLayer>;
  MultiresModifierData stack{};
  std::vector<MultiresSculptLayer *> layers;
  std::vector<float (*)[3]> pages;
  for (int i = 0; i < 10; ++i) {
    auto *layer = MEM_new<MultiresSculptLayer>("F2 ten layer");
    layer->level = 1;
    layer->grids_num = 2;
    layer->disps = MEM_new_array_zeroed<MDisps>(2, "F2 descriptors");
    layer->disps[0] = {4, 1, MEM_new_array_zeroed<float[3]>(4, "F2 page"), nullptr};
    layer->disps[1] = {4, 1, nullptr, nullptr};
    layer->disps[0].disps[0][0] = float(i + 1);
    BLI_addtail(&stack.sculpt_layers, layer);
    layers.push_back(layer);
    pages.push_back(layer->disps[0].disps);
  }
  if (Runtime::adopt_writable_stack(layers)) {
    EXPECT_TRUE(Runtime::probe_detached_partition_stack(layers, {1}, {0}));
    for (size_t fault = 1; fault <= layers.size(); ++fault) {
      EXPECT_TRUE(Runtime::probe_detached_partition_stack(layers, {0}, {1}, fault));
    }
    for (size_t i = 0; i < layers.size(); ++i) {
      EXPECT_TRUE(Runtime::writable_binding(*layers[i]));
      EXPECT_EQ(layers[i]->disps[0].disps, pages[i]);
      float expected[4][3] = {};
      expected[0][0] = float(i + 1);
      EXPECT_EQ(std::memcmp(expected, pages[i], sizeof(expected)), 0);
      EXPECT_EQ(layers[i]->disps[1].disps, nullptr);
    }
  }
  else {
    ADD_FAILURE() << "Ten-layer master adoption failed";
  }
  clear(stack);
}

TEST_F(C025Stack, P02F3ExclusiveReturnExact)
{
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  unsigned char bytes[sizeof(float[3]) * 4];
  std::memcpy(bytes, first, sizeof(bytes));
  ASSERT_TRUE(adopt());
  const std::vector<MultiresSculptLayer *> layers{&a, &b};
  ASSERT_TRUE(Runtime::restore_exclusive_stack(layers));
  EXPECT_FALSE(Runtime::attached(a));
  EXPECT_FALSE(Runtime::attached(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  EXPECT_EQ(std::memcmp(bytes, first, sizeof(bytes)), 0);
  EXPECT_EQ(std::memcmp(bytes, last, sizeof(bytes)), 0);
  EXPECT_EQ(a.disps[1].disps, nullptr);
  EXPECT_EQ(a.disps[0].totdisp, 4);
  EXPECT_EQ(a.disps[0].level, 1);
  EXPECT_EQ(a.strength, 0.75f);
}

TEST_F(C025Stack, P02F3SharedLastRefusesEntireStack)
{
  ASSERT_TRUE(adopt());
  auto *snapshot = clone_detached_high_reader(b);
  ASSERT_NE(snapshot, nullptr);
  auto *first = a.disps[0].disps;
  auto *last = b.disps[0].disps;
  const std::vector<MultiresSculptLayer *> layers{&a, &b};
  EXPECT_FALSE(Runtime::restore_exclusive_stack(layers));
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
  EXPECT_EQ(a.disps[0].disps, first);
  EXPECT_EQ(b.disps[0].disps, last);
  EXPECT_EQ(snapshot->disps[0].disps, last);
  destroy_detached(*snapshot);
  EXPECT_TRUE(Runtime::restore_exclusive_stack(layers));
}

TEST_F(C025Stack, P02F3DuplicateAndNullRefused)
{
  ASSERT_TRUE(adopt());
  EXPECT_FALSE(Runtime::restore_exclusive_stack({&a, &a}));
  EXPECT_FALSE(Runtime::restore_exclusive_stack({&a, nullptr}));
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
}

TEST_F(C025Stack, P02F3ExistingMasterUntouched)
{
  ASSERT_TRUE(adopt());
  auto *runtime = a.high_owner_runtime;
  auto *page = a.disps[0].disps;
  ASSERT_TRUE(Runtime::restore_exclusive_stack({&b}));
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_EQ(a.high_owner_runtime, runtime);
  EXPECT_EQ(a.disps[0].disps, page);
  EXPECT_FALSE(Runtime::attached(b));
}

TEST_F(C025Stack, P02F3HiddenCompanionExact)
{
  MDisps source{}, destination{};
  source.level = destination.level = 1;
  source.totdisp = destination.totdisp = 4;
  source.hidden = MEM_new_array_zeroed<std::remove_pointer_t<decltype(source.hidden)>>(
      1, "F3 visibility");
  ASSERT_NE(source.hidden, nullptr);
  std::memset(source.hidden, 0x05, MEM_allocN_len(source.hidden));
  EXPECT_TRUE(Runtime::copy_partition_hidden(source, destination));
  EXPECT_NE(source.hidden, destination.hidden);
  if (destination.hidden) {
    EXPECT_EQ(MEM_allocN_len(source.hidden), MEM_allocN_len(destination.hidden));
    EXPECT_EQ(std::memcmp(source.hidden, destination.hidden,
                          MEM_allocN_len(source.hidden)), 0);
    EXPECT_FALSE(Runtime::copy_partition_hidden(source, destination));
    MEM_delete(destination.hidden);
  }
  MEM_delete(source.hidden);
}

TEST_F(C025Stack, P02F3HiddenCompanionRejectMetadata)
{
  MDisps source{}, destination{};
  source.level = 1;
  destination.level = 2;
  EXPECT_FALSE(Runtime::copy_partition_hidden(source, destination));
  EXPECT_EQ(destination.hidden, nullptr);
  destination.level = 1;
  EXPECT_TRUE(Runtime::copy_partition_hidden(source, destination));
  EXPECT_EQ(destination.hidden, nullptr);
  EXPECT_FALSE(Runtime::copy_partition_hidden(source, source));
}

TEST_F(C025Stack, P02F3VisibilityPreparationFaultPreservesMaster)
{
  ASSERT_TRUE(adopt());
  auto *page = a.disps[0].disps;
  unsigned char original[4 * sizeof(float[3])];
  std::memcpy(original, page, sizeof(original));
  auto *hidden = MEM_new_array_zeroed<std::remove_pointer_t<decltype(a.disps[0].hidden)>>(
      1, "F3 fault visibility");
  ASSERT_NE(hidden, nullptr);
  std::memset(hidden, 0x05, MEM_allocN_len(hidden));
  a.disps[0].hidden = hidden;
  for (size_t fault = 1; fault <= 2; ++fault) {
    EXPECT_TRUE(Runtime::probe_visibility_preparation_fault(a, {0, 1}, fault));
    EXPECT_TRUE(Runtime::writable_binding(a));
    EXPECT_EQ(a.disps[0].disps, page);
    EXPECT_EQ(a.disps[0].hidden, hidden);
    EXPECT_EQ(std::memcmp(original, page, sizeof(original)), 0);
    EXPECT_EQ(reinterpret_cast<unsigned char *>(hidden)[0], 0x05);
  }
  a.disps[0].hidden = nullptr;
  MEM_delete(hidden);
}

TEST_F(C025Stack, P02F4JournalRollbackExact)
{
  ASSERT_TRUE(adopt());
  Runtime::DetachedPartitionLayer a0, a1, b0, b1;
  ASSERT_TRUE(a0.initialize(a, {0}));
  ASSERT_TRUE(a1.initialize(a, {1}));
  ASSERT_TRUE(b0.initialize(b, {0}));
  ASSERT_TRUE(b1.initialize(b, {1}));
  const std::vector<MultiresSculptLayer *> source{&a, &b};
  const std::vector<MultiresSculptLayer *> first{&a0.layer(), &b0.layer()};
  const std::vector<MultiresSculptLayer *> second{&a1.layer(), &b1.layer()};
  ASSERT_TRUE(Runtime::bind_partition_reader_stack(source, first, second, {0}, {1}));
  auto *page_a = a.disps[0].disps;
  auto *page_b = b.disps[0].disps;
  auto *owner_a = a.high_owner_runtime;
  auto *owner_b = b.high_owner_runtime;
  unsigned char bytes[4 * sizeof(float[3])];
  std::memcpy(bytes, page_a, sizeof(bytes));
  {
    Runtime::PartitionJournal journal;
    EXPECT_FALSE(Runtime::begin_partition_journal(source, first, second, {0}, {0}, journal));
    EXPECT_FALSE(journal.pending());
    EXPECT_TRUE(Runtime::writable_binding(a));
    ASSERT_TRUE(Runtime::begin_partition_journal(source, first, second, {0}, {1}, journal));
    EXPECT_TRUE(journal.pending());
    for (const auto *group : {&source, &first, &second}) {
      for (auto *layer : *group) {
        EXPECT_TRUE(Runtime::valid_binding(*layer));
        EXPECT_FALSE(Runtime::writable_binding(*layer));
        EXPECT_FALSE(Runtime::retire(*layer));
        EXPECT_FALSE(Runtime::materialize(*layer));
      }
    }
    EXPECT_FALSE(Runtime::begin_partition_journal(source, first, second, {0}, {1}, journal));
    journal.rollback();
    EXPECT_FALSE(journal.pending());
    ASSERT_TRUE(Runtime::begin_partition_journal(source, first, second, {0}, {1}, journal));
    /* Simulate the enclosing Undo operation returning failure: destructor rollback. */
  }
  EXPECT_TRUE(Runtime::writable_binding(a));
  EXPECT_TRUE(Runtime::writable_binding(b));
  EXPECT_EQ(a.high_owner_runtime, owner_a);
  EXPECT_EQ(b.high_owner_runtime, owner_b);
  EXPECT_EQ(a.disps[0].disps, page_a);
  EXPECT_EQ(b.disps[0].disps, page_b);
  EXPECT_EQ(std::memcmp(bytes, page_a, sizeof(bytes)), 0);
  EXPECT_EQ(std::memcmp(bytes, page_b, sizeof(bytes)), 0);
  EXPECT_EQ(a0.layer().disps[0].disps, page_a);
  EXPECT_EQ(b0.layer().disps[0].disps, page_b);
  EXPECT_EQ(a1.layer().disps[0].disps, nullptr);
  EXPECT_EQ(b1.layer().disps[0].disps, nullptr);
  for (auto *layer : first) EXPECT_FALSE(Runtime::writable_binding(*layer));
  for (auto *layer : second) EXPECT_FALSE(Runtime::writable_binding(*layer));
}

TEST_F(C025Stack, P02F4JournalPublishRetainsOriginal)
{
  ASSERT_TRUE(adopt());
  Runtime::DetachedPartitionLayer a0, a1, b0, b1;
  ASSERT_TRUE(a0.initialize(a, {0}));
  ASSERT_TRUE(a1.initialize(a, {1}));
  ASSERT_TRUE(b0.initialize(b, {0}));
  ASSERT_TRUE(b1.initialize(b, {1}));
  const std::vector<MultiresSculptLayer *> source{&a, &b};
  const std::vector<MultiresSculptLayer *> first{&a0.layer(), &b0.layer()};
  const std::vector<MultiresSculptLayer *> second{&a1.layer(), &b1.layer()};
  ASSERT_TRUE(Runtime::bind_partition_reader_stack(source, first, second, {0}, {1}));
  auto *page_a = a.disps[0].disps;
  auto *page_b = b.disps[0].disps;
  Runtime::PartitionJournal journal;
  ASSERT_TRUE(Runtime::begin_partition_journal(source, first, second, {0}, {1}, journal));
  journal.publish();
  EXPECT_FALSE(journal.pending());
  journal.rollback();  /* Already irrevocable. */
  for (auto *layer : source) {
    EXPECT_TRUE(Runtime::valid_binding(*layer));
    EXPECT_FALSE(Runtime::writable_binding(*layer));
  }
  for (auto *layer : first) EXPECT_TRUE(Runtime::writable_binding(*layer));
  for (auto *layer : second) EXPECT_TRUE(Runtime::writable_binding(*layer));
  EXPECT_EQ(a.disps[0].disps, page_a);
  EXPECT_EQ(b.disps[0].disps, page_b);
  ASSERT_TRUE(Runtime::retire(a));
  ASSERT_TRUE(Runtime::retire(b));
  EXPECT_EQ(a0.layer().disps[0].disps, page_a);
  EXPECT_EQ(b0.layer().disps[0].disps, page_b);
  EXPECT_EQ(page_a[0][1], 17.0f);
  EXPECT_EQ(page_b[0][1], 17.0f);
}

class F4RecProposal : public testing::Test {
 protected:
  using Plan = multires_layer_residual::SeparateCorrectionPlan;
  MultiresSculptLayer source{}, first{}, second{};
  Plan plan;

  void SetUp() override
  {
    namespace storage = multires_layer_residual;
    for (auto *layer : {&source, &first, &second}) {
      layer->sculpt_uid = 7;
      layer->level = 2;
    }
    MultiresLayerAxisStage axis[2]{};
    MultiresLayerResidualStage low[2]{};
    for (int i = 0; i < 2; ++i) {
      axis[i].corner_id = low[i].corner_id = 11 + i * 10;
      axis[i].sample = 4;
      axis[i].high[0] = -0.0f;
      axis[i].tangent_z = float(i + 1);
      low[i].sample = 0;
      low[i].high[0] = float(i + 2);
      low[i].low[2] = -0.125f;
      storage::AxisRecord ar{7, axis[i].corner_id, 2, 4};
      storage::Record lr{7, low[i].corner_id, 2, 0};
      std::memcpy(ar.expected_high.data(), axis[i].high, sizeof(axis[i].high));
      std::memcpy(&ar.tangent_z, &axis[i].tangent_z, sizeof(ar.tangent_z));
      std::memcpy(lr.expected_high.data(), low[i].high, sizeof(low[i].high));
      std::memcpy(lr.low.data(), low[i].low, sizeof(low[i].low));
      auto &target = i == 0 ? plan.first : plan.second;
      target.axis.push_back(ar);
      target.low.push_back(lr);
    }
    ASSERT_TRUE(axis_stage_set_detached(source, Span<MultiresLayerAxisStage>(axis, 2)));
    ASSERT_TRUE(residual_stage_set_detached(source, Span<MultiresLayerResidualStage>(low, 2)));
  }

  void TearDown() override
  {
    for (auto *layer : {&source, &first, &second}) {
      MEM_SAFE_DELETE(layer->axis_stage);
      MEM_SAFE_DELETE(layer->residual_stage);
    }
  }
};

TEST_F(F4RecProposal, P02F4RecNativeRowsIndependent)
{
  ASSERT_TRUE(prepare_separate_rec_proposal(source, plan, first, second));
  ASSERT_EQ(first.axis_stage_num, 1);
  ASSERT_EQ(second.axis_stage_num, 1);
  ASSERT_EQ(first.residual_stage_num, 1);
  ASSERT_EQ(second.residual_stage_num, 1);
  EXPECT_NE(first.axis_stage, source.axis_stage);
  EXPECT_NE(second.axis_stage, source.axis_stage);
  EXPECT_NE(first.axis_stage, second.axis_stage);
  EXPECT_NE(first.residual_stage, second.residual_stage);
  EXPECT_NE(first.residual_stage, source.residual_stage);
  EXPECT_NE(second.residual_stage, source.residual_stage);
  for (int i = 0; i < 2; ++i) {
    auto &dst = i == 0 ? first : second;
    EXPECT_EQ(dst.axis_stage[0].corner_id, source.axis_stage[i].corner_id);
    EXPECT_EQ(std::memcmp(dst.axis_stage[0].high, source.axis_stage[i].high,
                          sizeof(float[3])), 0);
    EXPECT_EQ(dst.axis_stage[0].tangent_z, source.axis_stage[i].tangent_z);
    EXPECT_EQ(dst.residual_stage[0].corner_id, source.residual_stage[i].corner_id);
    EXPECT_EQ(std::memcmp(dst.residual_stage[0].low, source.residual_stage[i].low,
                          sizeof(float[3])), 0);
  }
  EXPECT_FALSE(prepare_separate_rec_proposal(source, plan, first, second));
  EXPECT_EQ(source.axis_stage_num, 2);
  EXPECT_EQ(source.residual_stage_num, 2);
}

TEST_F(F4RecProposal, P02F4RecMutationAndDuplicateRefused)
{
  auto invalid = plan;
  invalid.second.low.front() = invalid.first.low.front();
  EXPECT_FALSE(prepare_separate_rec_proposal(source, invalid, first, second));
  invalid = plan;
  invalid.second.axis.front().expected_high[0] ^= 1u;
  EXPECT_FALSE(prepare_separate_rec_proposal(source, invalid, first, second));
  invalid = plan;
  invalid.first.low.clear();
  EXPECT_FALSE(prepare_separate_rec_proposal(source, invalid, first, second));
  EXPECT_FALSE(correction_stage_present(first));
  EXPECT_FALSE(correction_stage_present(second));
  EXPECT_TRUE(axis_stage_valid(source));
  EXPECT_TRUE(residual_stage_valid(source));
  EXPECT_TRUE(prepare_separate_rec_proposal(source, plan, first, second));
}

}  // namespace blender::bke::multires_layers::tests
