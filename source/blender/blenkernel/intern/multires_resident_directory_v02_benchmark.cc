/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <chrono>
#include <cstdio>
#include <memory>
#include "testing/testing.h"
#include "multires_resident_directory_v01.hh"

namespace blender::bke::multires_layers::tests {

/* Explicitly opt in: this diagnostic allocates up to two 300k-page directories
 * with 81 samples per page, plus metadata. It has no timing assertions. */
TEST(MultiresResidentDirectoryV02, DISABLED_ResidentScale)
{
  using D = ResidentDisplacementDirectory;
  using Clock = std::chrono::steady_clock;
  const auto elapsed = [](auto start, auto end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
  };
  constexpr int samples = 81;
  float initial[samples][3] = {};
  initial[0][0] = 1;
  std::printf("M05_V02_LAYOUT token=%zu block=%zu\n",
              sizeof(SharedDisplacementPage),
              SharedDisplacementPage::sharing_info_size_for_audit());
  for (const size_t count : {size_t(1000), size_t(10000), size_t(100000), size_t(300000)}) {
    D master(count, samples);
    for (size_t grid = 0; grid < count; ++grid) {
      ASSERT_TRUE(master.replace(grid, initial));
    }
    std::vector<D::GridWrite> region;
    for (size_t grid = 0; grid < count; grid += 100) {
      region.push_back({grid, D::WriteMode::Partial});
    }
    for (int repeat = 0; repeat < 3; ++repeat) {
      double deep_ms, deep_release_ms;
      {
        const auto start = Clock::now();
        auto deep = std::make_unique<D>(count, samples);
        for (size_t grid = 0; grid < count; ++grid) {
          ASSERT_TRUE(deep->replace(grid, master.page(grid).data()));
        }
        const auto ready = Clock::now();
        EXPECT_NE(deep->page(count - 1).data(), master.page(count - 1).data());
        deep.reset();
        const auto released = Clock::now();
        deep_ms = elapsed(start, ready);
        deep_release_ms = elapsed(ready, released);
      }
      const auto start = Clock::now();
      auto snapshot = std::make_unique<D>(master);
      const auto ready = Clock::now();
      ASSERT_EQ(snapshot->page(count - 1).data(), master.page(count - 1).data());
      const auto write_result = snapshot->write_region(
          region, [](const std::vector<D::WritableGrid> &grids) noexcept {
            for (const auto &grid : grids) {
              grid.data[0][0] = 2;
            }
          });
      const auto written = Clock::now();
      ASSERT_EQ(write_result, D::WriteResult::Success);
      EXPECT_EQ(master.page(0).data()[0][0], 1);
      EXPECT_EQ(snapshot->page(0).data()[0][0], 2);
      snapshot.reset();
      const auto released = Clock::now();
      std::printf("M05_V02_SCALE pages=%zu samples=%d repeat=%d deep_ms=%.3f "
                  "deep_release_ms=%.3f share_ms=%.3f regional_ms=%.3f release_ms=%.3f "
                  "deep_payload_bytes=%llu region_payload_bytes=%llu\n",
                  count, samples, repeat, deep_ms, deep_release_ms, elapsed(start, ready),
                  elapsed(ready, written), elapsed(written, released),
                  static_cast<unsigned long long>(count * samples * sizeof(float[3])),
                  static_cast<unsigned long long>(region.size() * samples * sizeof(float[3])));
    }
  }
}

}  // namespace blender::bke::multires_layers::tests
