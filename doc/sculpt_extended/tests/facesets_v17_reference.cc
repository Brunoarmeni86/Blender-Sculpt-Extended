/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_facesets_edit_math_rc10.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_facesets_grid_undo_v17.hh"
#include <cassert>
#include <cstdio>
#include <algorithm>
#include <array>
#include <limits>
#include <vector>
#include "../../../source/blender/blenkernel/BKE_sculpt_facesets_quad_domain_v18.hh"
#include "../../../source/blender/blenkernel/intern/subdiv_ccg_eval_schedule_t11.hh"
#include "../../../source/blender/blenkernel/BKE_sculpt_facesets_quad_edit_v18.hh"
#include "../../../source/blender/blenkernel/BKE_sculpt_facesets_quad_adjacency_v18.hh"
#include "../../../source/blender/blenkernel/BKE_sculpt_facesets_swept_selection_v18.hh"
#include "../../../source/blender/editors/sculpt_paint/mesh/sculpt_facesets_sweep_v18.hh"

struct Grid {
  int *ids = nullptr;
  int level = 7, totid = 0, uniform_id = 1;
};
struct Allocation {
  static int live;
  static int allocations;
  static int *allocate(int count) { ++live; ++allocations; return new int[count]; }
  static void free(int *ids) { --live; delete[] ids; }
};
int Allocation::live = 0;
int Allocation::allocations = 0;
using Snapshot = blender::ed::sculpt_paint::undo::FaceSetGridSnapshotV17<Grid, Allocation>;

#include "../../../source/blender/blenkernel/BKE_multires_domain.hh"
#include "../../../source/blender/blenkernel/BKE_multires_transaction.hh"
#include "../../../source/blender/blenkernel/BKE_multires_owner_registry.hh"

#include "../../../source/blender/blenkernel/intern/multires_layer_corner_identity.hh"

static void test_corner_identity_contract()
{
  using blender::bke::multires_layers::detail::corner_identity_lookup;
  const int old_ids[] = {101, 202, 303};
  const int current[] = {303, 101, 101, 404, 0, -1};
  int map[6] = {};
  int counts[3] = {};
  int maximum = 0;
  assert(corner_identity_lookup(old_ids, 3, current, 6, map, counts, maximum));
  assert(maximum == 303);
  assert(map[0] == 2 && map[1] == 0 && map[2] == 0);
  assert(map[3] == -1 && map[4] == -1 && map[5] == -1);
  assert(counts[0] == 2 && counts[1] == 0 && counts[2] == 1);
  const int duplicate[] = {101, 101, 303};
  const int invalid[] = {101, 0, 303};
  assert(!corner_identity_lookup(duplicate, 3, current, 6, map, counts, maximum));
  assert(!corner_identity_lookup(invalid, 3, current, 6, map, counts, maximum));
  assert(!corner_identity_lookup(nullptr, 3, current, 6, map, counts, maximum));
  assert(!corner_identity_lookup(old_ids, 3, nullptr, 6, map, counts, maximum));
  assert(!corner_identity_lookup(old_ids, -1, current, 6, map, counts, maximum));
  assert(corner_identity_lookup(nullptr, 0, nullptr, 0, nullptr, nullptr, maximum));
  assert(maximum == 0);
  std::printf("MULTIRES_CORNER_IDENTITY_PASS cases=7\n");
}

static void test_rejected_transaction_preserves_data()
{
  using namespace blender::bke::multires_transaction;
  namespace md = blender::bke::multires_domain;
  struct Payload {
    std::vector<int> l0, hr, binding;
  };
  const Payload original{{1, 2, 3}, {4, 5, 6, 7}, {101, 102, 103}};
  for (int failure = 0; failure < 5; ++failure) {
    Payload live = original;
    Payload staged = live;
    staged.l0[0] = 99;
    staged.hr[0] = 99;
    staged.binding[0] = 999;
    Plan transaction(1024);
    if (transaction.reserve(failure == 0 ? 1025 : 16, sizeof(int))) {
      const bool descriptor_valid = md::color_descriptor_valid(
          failure == 1 ? 14 : 3, failure == 2 ? 4 : 3, failure == 3 ? 24 : 25, true);
      if (transaction.seal(descriptor_valid && failure != 4) &&
          transaction.mark_published()) {
        live = staged;
      }
    }
    assert(transaction.state() == State::Aborted);
    assert(live.l0 == original.l0);
    assert(live.hr == original.hr);
    assert(live.binding == original.binding);
    assert(!transaction.mark_published());
  }
  Payload live = original;
  Payload staged = original;
  staged.l0[0] = 99;
  staged.hr[0] = 99;
  staged.binding[0] = 999;
  Plan valid(1024);
  assert(valid.reserve(16, sizeof(int)));
  assert(md::color_descriptor_valid(3, 3, 25, true));
  assert(valid.seal(true));
  assert(valid.mark_published());
  live = staged;
  assert(live.l0 == staged.l0 && live.hr == staged.hr && live.binding == staged.binding);
  assert(valid.state() == State::Published);
  std::printf("MULTIRES_REJECTED_TRANSACTION_PASS negative=5 positive=1\n");
}

/* Reference model: reject any missing, wrong-domain or wrong-size writer
 * before publishing either payload. This does not exercise native RNA writers. */
static void test_l0_hr_writer_preflight()
{
  using namespace blender::bke::multires_transaction;
  int rejected = 0, accepted = 0;
  for (const int count : {0, 4}) {
    for (const bool reindex : {false, true}) {
      for (int fault = -1; fault < 15; ++fault) {
        const int writer = fault < 0 ? -1 : fault / 3;
        const int defect = fault < 0 ? -1 : fault % 3;
        const std::vector<int> original_l0(count, 7), original_hr(count, 11);
        auto l0 = original_l0, hr = original_hr;
        auto staged_l0 = l0, staged_hr = hr;
        std::fill(staged_l0.begin(), staged_l0.end(), 19);
        std::fill(staged_hr.begin(), staged_hr.end(), 23);
        bool valid = true;
        for (int i = reindex ? 0 : 1; i < 5; ++i) {
          const bool acquired = i != writer || defect != 0;
          const bool domain_valid = i != writer || defect != 1;
          const int size = i == writer && defect == 2 ? count + 1 : count;
          valid = valid && writer_valid(acquired, domain_valid, size, count);
        }
        Plan plan(1024);
        assert(plan.reserve(std::size_t(count), 2 * sizeof(int)));
        const bool expected = fault < 0 || (!reindex && writer == 0);
        assert(valid == expected);
        if (plan.seal(valid)) {
          assert(plan.mark_published());
          if (reindex) {
            l0.swap(staged_l0);
          }
          hr.swap(staged_hr);
          assert(l0 == std::vector<int>(count, reindex ? 19 : 7));
          assert(hr == std::vector<int>(count, 23));
          ++accepted;
        }
        else {
          assert(plan.state() == State::Aborted);
          assert(!plan.mark_published());
          assert(l0 == original_l0 && hr == original_hr);
          ++rejected;
        }
      }
    }
  }
  assert(rejected == 54 && accepted == 10);
  std::printf("MULTIRES_L0_HR_WRITER_MODEL_PASS negative=%d positive=%d\n", rejected, accepted);
}

/* Fault injection for staged ownership, not Blender allocator failure recovery. */
static void test_staged_payload_ownership()
{
  using namespace blender::bke::multires_transaction;
  const int initial_live = Allocation::live;
  for (int fault = 0; fault <= 3; ++fault) {
    std::array<int *, 3> live{}, staged{};
    for (int i = 0; i < 3; ++i) {
      live[i] = Allocation::allocate(4);
      std::fill_n(live[i], 4, i + 1);
    }
    const auto original = live;
    Plan plan(1024);
    assert(plan.reserve(12, sizeof(int)));
    for (int i = 0; i < fault; ++i) {
      staged[i] = Allocation::allocate(4);
      std::fill_n(staged[i], 4, i + 11);
    }
    if (plan.seal(fault == 3)) {
      live.swap(staged);
      assert(plan.mark_published());
    }
    for (int i = 0; i < 3; ++i) {
      assert(live[i][0] == i + (fault == 3 ? 11 : 1));
      if (fault != 3) {
        assert(live[i] == original[i]);
      }
      if (staged[i]) {
        Allocation::free(staged[i]);
      }
      Allocation::free(live[i]);
    }
    assert(Allocation::live == initial_live);
  }
  std::printf("MULTIRES_STAGED_OWNERSHIP_PASS negative=3 positive=1\n");
}

/* Cumulative model: five payload families plus counter and output bits.
 * This deliberately tests the shared Plan, not native Mesh writers. */
static void test_t03_cumulative_publication()
{
  using namespace blender::bke::multires_transaction;
  const int initial_live = Allocation::live;
  for (int fault = 0; fault <= 7; ++fault) {
    std::array<int *, 5> live{}, staged{};
    for (int i = 0; i < 5; ++i) {
      live[i] = Allocation::allocate(4);
      std::fill_n(live[i], 4, i + 1);
    }
    const auto original = live;
    int counter = 42;
    unsigned reset_bits = 0x5;
    Plan plan(1024);
    assert(plan.reserve(20, sizeof(int)));
    for (int i = 0; i < std::min(fault, 5); ++i) {
      staged[i] = Allocation::allocate(4);
      std::fill_n(staged[i], 4, i + 11);
    }
    if (plan.seal(fault == 7)) {
      live.swap(staged);
      counter = 47;
      reset_bits = 0xA;
      assert(plan.mark_published());
    }
    assert(counter == (fault == 7 ? 47 : 42));
    assert(reset_bits == (fault == 7 ? 0xA : 0x5));
    for (int i = 0; i < 5; ++i) {
      for (int j = 0; j < 4; ++j) {
        assert(live[i][j] == i + (fault == 7 ? 11 : 1));
      }
      if (fault != 7) {
        assert(live[i] == original[i]);
      }
      if (staged[i]) {
        Allocation::free(staged[i]);
      }
      Allocation::free(live[i]);
    }
    assert(Allocation::live == initial_live);
  }
  std::printf("MULTIRES_T03_CUMULATIVE_MODEL_PASS negative=7 positive=1\n");
}

static void test_sparse_regions()
{
  using namespace blender::bke::multires_transaction;
  SparseRegions regions(100000);
  assert(regions.add(10) && regions.add(10) && regions.add(20));
  assert(!regions.add(100000));
  assert(regions.indices().size() == 2);
  Plan exact(128);
  assert(regions.reserve_payload(exact, 64) && exact.bytes() == 128);
  Plan insufficient(127);
  assert(!regions.reserve_payload(insufficient, 64));
  const auto original = regions.indices();
  assert(!regions.expand_one_ring([](std::size_t i) {
    return std::array<std::size_t, 2>{i + 1, 100000};
  }));
  assert(regions.indices() == original);
  assert(regions.expand_one_ring([](std::size_t i) {
    return std::array<std::size_t, 2>{i - 1, i + 1};
  }));
  assert((regions.indices() == std::vector<std::size_t>{9, 10, 11, 19, 20, 21}));
  SparseRegions empty(0);
  assert(!empty.add(0));
  assert(empty.expand_one_ring([](std::size_t i) {
    return std::array<std::size_t, 1>{i};
  }));
  SparseRegions dense(65536);
  for (std::size_t i = 0; i < 65536; i += 4) {
    assert(dense.add(i));
  }
  assert(dense.expand_one_ring([](std::size_t i) {
    return std::array<std::size_t, 5>{i + 3, i + 1, i + 2, i, i + 1};
  }));
  assert(dense.indices().size() == 65536);
  for (std::size_t i = 0; i < 65536; ++i) {
    assert(dense.indices()[i] == i);
  }
  const auto full = dense.indices();
  assert(!dense.expand_one_ring([](std::size_t i) {
    return std::array<std::size_t, 2>{i, i + 1};
  }));
  assert(dense.indices() == full);
  Plan dense_budget(65536 * 64);
  assert(dense.reserve_payload(dense_budget, 64));
  std::printf("MULTIRES_SPARSE_DENSE_REFERENCE_PASS indices=65536\n");
  std::printf("MULTIRES_SPARSE_REGIONS_PASS\n");
}

static void test_quad_domain_v18()
{
  test_sparse_regions();
  test_t03_cumulative_publication();
  test_staged_payload_ownership();
  test_l0_hr_writer_preflight();
  test_corner_identity_contract();
  test_rejected_transaction_preserves_data();
  {
    using namespace blender::bke::multires_transaction;
    Plan p(1024);
    assert(p.reserve(128, 4));
    assert(!p.reserve(std::numeric_limits<std::size_t>::max(), 4));
    assert(p.state() == State::Aborted && p.bytes() == 512);
    Plan invalid(1024);
    assert(!invalid.seal(false) && !invalid.mark_published());
    Plan ready(1024);
    assert(ready.reserve(256, 4) && ready.seal(true));
    assert(ready.abort() && !ready.mark_published());
    std::printf("MULTIRES_SHARED_TRANSACTION_PASS\n");
  }
  using blender::bke::multires_orientation::Orientation;
  namespace md = blender::bke::multires_domain;
  for (int level = 1; level <= 8; ++level) {
    for (const auto domain : {md::Domain::Points, md::Domain::Cells}) {
      const int n = md::stride(domain, level);
      for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
          const int i = md::index(domain, level, x, y, Orientation::Reversed);
          assert(i == x * n + y);
          assert(md::index(domain, level, i % n, i / n, Orientation::Reversed) == y * n + x);
          assert(md::index(domain, level, x, y, Orientation::Incompatible) == -1);
        }
      }
    }
  }
  for (int level = 1; level <= 13; ++level) {
    const int n = md::side(level);
    assert(md::color_descriptor_valid(level, level, n * n, true));
    assert(md::color_descriptor_valid(level, 0, 0, false));
    assert(md::color_descriptor_valid(level, level, 0, false));
    assert(!md::color_descriptor_valid(level, level, n * n - 1, true));
    assert(!md::color_descriptor_valid(level, level + 1, n * n, true));
    assert(md::color_descriptor_valid(level, level, n * n, false));
    assert(!md::color_descriptor_valid(level, 0, n * n, false));
    assert(!md::color_descriptor_valid(level, level, n * n - 1, false));
    assert(!md::color_descriptor_valid(level, level, 1, false));
    assert(!md::color_descriptor_valid(level, level + 1, 0, false));
  }
  assert(!md::color_descriptor_valid(0, 0, 0, false));
  assert(!md::color_descriptor_valid(14, 14, 0, true));
  std::printf("MULTIRES_COLOR_DESCRIPTOR_PASS cases=93\n");
  std::printf("MULTIRES_SHARED_DOMAIN_PASS levels=8\n");
  using namespace blender::bke::facesets_quad_v18;
  int level_pairs = 0;
  for (int live = 1; live <= 8; ++live) {
    for (int master = live; master <= 8; ++master) {
      const int ls = (1 << (live - 1)) + 1;
      const int ms = (1 << (master - 1)) + 1;
      const int cells = ms - 1;
      std::vector<int> owners(cells * cells, 0);
      for (int y = 0; y < ls - 1; ++y) {
        for (int x = 0; x < ls - 1; ++x) {
          const QuadFootprint q = footprint(ls, ms, x, y);
          assert(q.valid() && q.span == (ms - 1) / (ls - 1));
          const int index = legacy_sample_index(ls, ms, x, y);
          assert(index >= 0 && index < ms * ms);
          assert(index % ms >= q.x && index % ms < q.x + q.span);
          assert(index / ms >= q.y && index / ms < q.y + q.span);
          if (ls == ms) { assert(index == y * ms + x); }
          for (int yy = q.y; yy < q.y + q.span; ++yy) {
            for (int xx = q.x; xx < q.x + q.span; ++xx) {
              assert(xx >= 0 && xx < cells && yy >= 0 && yy < cells);
              ++owners[yy * cells + xx];
            }
          }
        }
      }
      assert(std::all_of(owners.begin(), owners.end(), [](int n) { return n == 1; }));
      ++level_pairs;
    }
  }
  assert(!footprint(1, 65, 0, 0).valid());  // L0 is not a CCG grid.
  assert(!footprint(65, 33, 0, 0).valid());
  assert(!footprint(4, 65, 0, 0).valid());
  assert(!footprint(65, 65, 64, 0).valid());
  assert(!footprint(65, 65, -1, 0).valid());
  assert(legacy_sample_index(65, 65, 0, 64) == -1);
  std::printf("FACESETS_V18_QUAD_DOMAIN_PASS level_pairs=%d\n", level_pairs);
}

static void test_quad_region_summary_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  constexpr int side = 5, cells = side - 1;
  std::array<int, cells * cells> dense;
  dense.fill(7);
  const QuadGridView uniform{side, 7, nullptr, 0};
  const QuadGridView view{side, 0, dense.data(), int(dense.size())};
  const auto full = footprint(2, side, 0, 0);
  assert(summarize(uniform, full).id == 7);
  assert(summarize(view, full).kind == RegionKind::Uniform);
  dense[3] = 9;
  const auto original = dense;
  assert(summarize(view, full).kind == RegionKind::Mixed);
  assert(summarize(view, footprint(3, side, 0, 0)).id == 7);
  assert(summarize(view, footprint(3, side, 1, 0)).kind == RegionKind::Mixed);
  assert(summarize(view, footprint(side, side, 3, 0)).id == 9);
  QuadGridView corners[] = {uniform, uniform, view, uniform, uniform};
  assert(summarize_base_face(corners, 5).kind == RegionKind::Mixed);
  assert(summarize_base_face(corners, 4).kind == RegionKind::Mixed);
  assert(summarize_base_face(corners, 2).kind == RegionKind::Invalid);
  assert(dense == original);  // Read-only level switches preserve fine IDs.
  corners[2] = uniform;
  assert(summarize_base_face(corners, 5).id == 7);
  corners[2] = {3, 7, nullptr, 0};
  assert(summarize_base_face(corners, 5).kind == RegionKind::Invalid);
  dense[15] = 0;
  assert(summarize(view, full).kind == RegionKind::Invalid); // mixed must not hide invalid.
  assert(summarize({side, 7, dense.data(), 3}, full).kind == RegionKind::Invalid);
  assert(summarize(uniform, {3, 3, 2}).kind == RegionKind::Invalid);
  assert(summarize({side, 7, nullptr, 1}, full).kind == RegionKind::Invalid);
  for (int a = 0; a <= 3; ++a) {
    for (int b = 0; b <= 3; ++b) {
      for (int c = 0; c <= 3; ++c) {
        const auto lhs = merge(merge(from_id(a), from_id(b)), from_id(c));
        const auto rhs = merge(from_id(a), merge(from_id(b), from_id(c)));
        assert(lhs.kind == rhs.kind && lhs.id == rhs.id);
      }
    }
  }
  std::printf("FACESETS_V18_REGION_SUMMARY_PASS\n");
}

static void test_quad_edit_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  constexpr int side = 5, cells = side - 1, count = cells * cells;
  std::vector<QuadGrid> live(5, QuadGrid{side, 2, {}});
  live[0].ids.assign(count, 2);
  live[0].ids[15] = 8;
  std::array<uint8_t, count> hidden{};
  hidden[0] = 1;
  std::vector<GridDelta> delta;
  const auto original = live[0].ids;
  const EditRequest req{0, footprint(3, side, 0, 0), 7, hidden.data(), count};
  assert(stage_edits(live, {req}, count * sizeof(int), delta) == EditResult::Staged);
  assert(live[0].ids == original && delta.size() == 1);
  exchange_edits(live, delta);
  assert(live[0].ids[0] == 2 && live[0].ids[1] == 7 &&
         live[0].ids[4] == 7 && live[0].ids[5] == 7);
  for (int i = 0; i < count; ++i) {
    if (i != 1 && i != 4 && i != 5) { assert(live[0].ids[i] == original[i]); }
  }
  exchange_edits(live, delta);
  assert(live[0].ids == original);
  exchange_edits(live, delta);
  assert(live[0].ids[1] == 7);
  assert(stage_edits(live, {req}, 0, delta) == EditResult::Unchanged && delta.empty());
  std::vector<EditRequest> polygon;
  for (int i = 0; i < 4; ++i) { polygon.push_back({i, {0, 0, cells}, 11}); }
  const auto before = live[0].ids;
  assert(stage_edits(live, polygon, count * sizeof(int), delta) == EditResult::OverBudget);
  assert(delta.empty() && live[0].ids == before && live[1].uniform_id == 2);
  auto invalid = polygon;
  invalid.back().grid = 99;
  assert(stage_edits(live, invalid, 4096, delta) == EditResult::Invalid && delta.empty());
  assert(stage_edits(live, {req, req}, 4096, delta) == EditResult::Invalid && delta.empty());
  assert(stage_edits(live, polygon, 4096, delta) == EditResult::Staged && delta.size() == 4);
  exchange_edits(live, delta);
  for (int i = 0; i < 4; ++i) { assert(live[i].ids.empty() && live[i].uniform_id == 11); }
  assert(live[4].ids.empty() && live[4].uniform_id == 2);
  exchange_edits(live, delta);
  assert(live[0].ids == before && live[1].ids.empty() && live[1].uniform_id == 2);
  std::printf("FACESETS_V18_QUAD_EDIT_PASS\n");
}

static void test_quad_adjacency_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  using E = QuadEdge;
  int checks = 0;
  for (int level = 1; level <= 8; ++level) {
    const int side = (1 << (level - 1)) + 1;
    const int cells = side - 1;
    QuadAdjacency graph(9, side);
    assert(connect_base_face(graph, 0, 4));
    assert(connect_base_face(graph, 4, 5));
    assert(graph.connect(0, E::XMax, 4, E::YMax, true));
    assert(graph.connect(0, E::XMax, 4, E::YMax, true));
    assert(!graph.connect(0, E::XMax, 8, E::XMax, false));
    assert(!graph.connect(4, E::YMax, 3, E::YMax, false));
    assert(!graph.connect(0, E::YMax, 0, E::YMax, false));
    for (int i = 0; i < cells; ++i) {
      const QuadAddress a{0, i, 0}, b{1, 0, i};
      assert(graph.neighbor(a, E::YMin) == b);
      assert(graph.neighbor(b, E::XMin) == a);
      const QuadAddress c{0, cells - 1, i}, d{4, cells - 1 - i, cells - 1};
      assert(graph.neighbor(c, E::XMax) == d);
      assert(graph.neighbor(d, E::YMax) == c);
      const QuadAddress open{8, cells - 1, i};
      assert(!graph.valid(graph.neighbor(open, E::XMax)));
      if (i + 1 < cells) {
        const QuadAddress inner{2, i, i}, right{2, i + 1, i};
        assert(graph.neighbor(inner, E::XMax) == right);
        assert(graph.neighbor(right, E::XMin) == inner);
      }
      ++checks;
    }
    assert(!graph.valid(graph.neighbor({99, 0, 0}, E::XMin)));
    assert(!graph.valid(graph.neighbor({0, -1, 0}, E::XMin)));
    assert(!graph.valid(graph.neighbor({0, 0, 0}, static_cast<E>(99))));
    // All four sides and both orientations, including the one-cell grid.
    for (int ea = 0; ea < 4; ++ea) {
      for (int eb = 0; eb < 4; ++eb) {
        for (bool reverse : {false, true}) {
          QuadAdjacency pair(2, side);
          assert(pair.connect(0, E(ea), 1, E(eb), reverse));
          for (int i = 0; i < cells; ++i) {
            const QuadAddress q{0, ea == 0 ? 0 : ea == 1 ? cells - 1 : i,
                                  ea == 2 ? 0 : ea == 3 ? cells - 1 : i};
            const auto n = pair.neighbor(q, E(ea));
            assert(pair.valid(n) && n.grid == 1);
            assert(pair.neighbor(n, E(eb)) == q);
            ++checks;
          }
        }
      }
    }
  }
  std::printf("FACESETS_V18_QUAD_ADJACENCY_PASS checks=%d\n", checks);
}

static void test_swept_selection_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  const std::array<Point2, 3> a{{{0, 0}, {10, 0}, {10, 10}}};
  const std::array<Point2, 3> b{{{0, 0}, {10, 10}, {0, 10}}};
  auto hit = [&](Point2 p, Point2 q, double r) {
    return swept_quad_hit(p, q, r, a, b);
  };
  assert(hit({5, 5}, {5, 5}, 0.1));   // No vertex or center requirement.
  assert(hit({1, 8}, {1, 8}, 0.1));
  assert(hit({-20, 5}, {30, 5}, 0));  // Both dabs miss; segment crosses.
  assert(!hit({-20, 5}, {-20, 5}, 0.5));
  assert(!hit({30, 5}, {30, 5}, 0.5));
  assert(hit({-1, 2}, {-1, 8}, 1));   // Tangent to outer edge.
  assert(!hit({-1, 2}, {-1, 8}, 0.99));
  assert(!hit({-1, -1}, {-1, -1}, 1)); // AABB overlap alone insufficient.
  assert(hit({-1, -1}, {-1, -1}, 1.5));
  assert(!hit({5, 5}, {5, 5}, -1));
  auto reversed = a;
  std::reverse(reversed.begin(), reversed.end());
  assert(swept_triangle_hit({5, 2}, {5, 2}, 0.1, reversed));
  const std::array<Point2, 3> thin{{{0, 0}, {100, 0}, {100, 0.01}}};
  assert(swept_triangle_hit({50, -1}, {50, 1}, 0, thin));
  const std::array<Point2, 3> line{{{0, 0}, {1, 0}, {2, 0}}};
  assert(swept_triangle_hit({1, 1}, {1, -1}, 0, line));
  assert(!swept_triangle_hit({3, 0}, {4, 0}, 0, line));
  auto invalid = b;
  invalid[0].x = std::numeric_limits<double>::quiet_NaN();
  assert(!swept_quad_hit({5, 5}, {5, 5}, 1, a, invalid));
  assert(!hit({std::numeric_limits<double>::infinity(), 0}, {0, 0}, 1));
  // Stroke subdivision and orientation invariance on integer fixtures.
  int checks = 0;
  for (int y = -2; y <= 12; ++y) {
    for (int x = -2; x <= 12; ++x) {
      const Point2 p{double(x - 4), double(y)};
      const Point2 m{double(x), double(y)};
      const Point2 q{double(x + 4), double(y)};
      for (double r : {0.0, 0.5, 1.0}) {
        const bool whole = hit(p, q, r);
        assert(whole == hit(q, p, r));
        assert(whole == (hit(p, m, r) || hit(m, q, r)));
        ++checks;
      }
    }
  }
  std::printf("FACESETS_V18_SWEPT_SELECTION_PASS checks=%d\n", checks);
}

static void test_native_sweep_math_v18()
{
  using namespace blender::ed::sculpt_paint::facesets_sweep_v18;
  using V = std::array<double, 3>;
  const V a{-2, 0, 0}, b{2, 0, 0}, p{0, 0.5, 0};
  assert(usable(a, b, 1));
  assert(!usable(a, b, 0.99));
  assert(!usable(a, a, 1));
  assert(!usable(a, b, 0));
  assert(!usable(a, V{0, 0, std::numeric_limits<double>::infinity()}, 1));
  assert(point_distance_sq(p, a, b) == 0.25);
  assert(point_distance_sq(p, b, a) == 0.25);
  assert(point_distance_sq(V{3, 0, 0}, a, b) == 1);
  assert(point_distance_sq(V{3, 0, 0}, b, b) == 1);
  assert(bounds_overlap(a, b, V{-0.1, 0.4, -0.1}, V{0.1, 0.6, 0.1}, 1));
  assert(!bounds_overlap(a, b, V{-0.1, 1.1, -0.1}, V{0.1, 2, 0.1}, 1));
  assert(!bounds_overlap(a, b, V{3.1, -1, -1}, V{4, 1, 1}, 1));
  int checks = 0;
  for (int x = -8; x <= 8; ++x) {
    for (int y = -4; y <= 4; ++y) {
      for (int z = -4; z <= 4; ++z) {
        const V q{0.5 * x, 0.5 * y, 0.5 * z};
        if (point_distance_sq(q, a, b) <= 1) {
          assert(bounds_overlap(a, b, q, q, 1));
        }
        assert(bounds_overlap(a, b, q, q, 1) == bounds_overlap(b, a, q, q, 1));
        ++checks;
      }
    }
  }
  std::printf("FACESETS_V18_NATIVE_SWEEP_MATH_PASS checks=%d\n", checks);
}

static void test_quad_writer_fix04()
{
  using namespace blender::bke::facesets_quad_v18;
  int checks = 0;
  for (int live = 1; live <= 8; ++live) {
    for (int master = live; master <= 8; ++master) {
      const int ls = (1 << (live - 1)) + 1;
      const int ms = (1 << (master - 1)) + 1;
      const int cells = ms - 1;
      const auto q = footprint(ls, ms, ls - 2, ls - 2);
      std::vector<int> ids(cells * cells, 1);
      const auto before = ids;
      assert(write_footprint(ids.data(), int(ids.size()), ms, q, 2) ==
             QuadWriteResult::Changed);
      for (int y = 0; y < cells; ++y) {
        for (int x = 0; x < cells; ++x) {
          const bool inside = x >= q.x && y >= q.y &&
                              x < q.x + q.span && y < q.y + q.span;
          assert(ids[y * cells + x] == (inside ? 2 : 1));
          ++checks;
        }
      }
      assert(write_footprint(ids.data(), int(ids.size()), ms, q, 2) ==
             QuadWriteResult::Unchanged);
      assert(write_footprint(ids.data(), int(ids.size()), ms, q, 1) ==
             QuadWriteResult::Changed);
      assert(ids == before);
      assert(write_footprint(ids.data(), int(ids.size()) - 1, ms, q, 2) ==
             QuadWriteResult::Refused);
      assert(ids == before);
    }
  }
  int ids[] = {1, 1, 1, 1};
  const bool protected_cells[] = {false, false, false, true};
  assert(write_footprint(ids, 4, 3, {0, 0, 2}, 2, protected_cells) ==
         QuadWriteResult::Refused);
  assert(std::all_of(ids, ids + 4, [](int id) { return id == 1; }));
  for (int bits = 0; bits < 16; ++bits) {
    float factors[4];
    for (int i = 0; i < 4; ++i) { factors[i] = float((bits >> i) & 1); }
    assert(cell_selected(factors, 4, 2, 0, 0, 0.5f) == (bits == 15));
    ++checks;
  }
  std::printf("FACESETS_V18_FIX04_QUAD_WRITER_PASS checks=%d\n", checks);
}

static void test_fix04_protection_import()
{
  using namespace blender::bke::facesets_quad_v18;
  QuadGrid dst{3, 7, {}};
  const int mixed[] = {1, 1, 2, 1, 1, 2, 1, 1, 2};
  assert(import_uniform_cells(3, mixed, 9, 0, dst) == LegacyImportResult::Mixed);
  assert(dst.side == 3 && dst.uniform_id == 7 && dst.ids.empty());
  assert(import_uniform_cells(3, mixed, 8, 0, dst) == LegacyImportResult::Invalid);
  assert(dst.uniform_id == 7);
  const int uniform[] = {2, 2, 2, 2, 2, 2, 2, 2, 2};
  assert(import_uniform_cells(3, uniform, 9, 0, dst) == LegacyImportResult::Converted);
  assert(dst.uniform_id == 2 && dst.ids.empty());
  std::vector<QuadGrid> live{dst};
  const uint8_t hidden[] = {1, 0, 0, 0};
  const uint8_t masked[] = {0, 1, 0, 0};
  std::vector<EditRequest> requests{{0, {0, 0, 2}, 3, hidden, 4, masked, 4}};
  std::vector<GridDelta> delta;
  assert(stage_edits(live, requests, 16, delta) == EditResult::Staged);
  assert(live[0].ids.empty());
  exchange_edits(live, delta);
  assert((live[0].ids == std::vector<int>{2, 2, 3, 3}));
  exchange_edits(live, delta);
  assert(live[0].ids.empty() && live[0].uniform_id == 2);
  requests[0].masked_count = 3;
  assert(stage_edits(live, requests, 16, delta) == EditResult::Invalid);
  assert(delta.empty() && live[0].ids.empty());
  const std::array<Point2, 3> a{{{0, 0}, {2, 0}, {2, 2}}};
  const std::array<Point2, 3> b{{{0, 0}, {2, 2}, {0, 2}}};
  assert(swept_quad_selected({-1, 1}, {3, 1}, 0.1, a, b, QuadProtection::Clear));
  assert(!swept_quad_selected({-1, 1}, {3, 1}, 0.1, a, b, QuadProtection::Blocked));
  assert(!swept_quad_selected({-1, 1}, {3, 1}, 0.1, a, b, QuadProtection::Unknown));
  std::printf("FACESETS_V18_FIX04_PROTECTION_IMPORT_PASS\n");
}

static void test_master_refinement_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  const std::vector<QuadGrid> live = {{3, 1, {1, 2, 3, 4}}, {3, 9, {}}};
  std::vector<QuadGrid> out = {{2, 99, {}}};
  assert(stage_master_refinement(live, 5, 63, out) == RefineResult::OverBudget);
  assert(out.size() == 1 && out[0].uniform_id == 99);
  assert(stage_master_refinement(live, 5, 64, out) == RefineResult::Staged);
  assert(out.size() == 2 && out[1].ids.empty() && out[1].uniform_id == 9);
  const std::vector<int> expected = {1,1,2,2,1,1,2,2,3,3,4,4,3,3,4,4};
  assert(out[0].ids == expected);
  auto invalid = live;
  invalid[1].side = 2;
  assert(stage_master_refinement(invalid, 5, 64, out) == RefineResult::Invalid);
  assert(out[0].ids == expected);
  assert(stage_master_refinement(live, 3, 0, out) == RefineResult::Unchanged);
  assert(stage_master_refinement(live, 2, 64, out) == RefineResult::Invalid);
  assert(live[0].ids.size() == 4 && out[0].ids == expected);
  std::printf("FACESETS_V18_MASTER_REFINEMENT_PASS\n");
}

static void test_quad_transpose_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  for (int level = 1; level <= 8; ++level) {
    const int cells = 1 << (level - 1);
    QuadGrid source{cells + 1, 1, {}};
    for (int i = 0; i < cells * cells; ++i) {
      source.ids.push_back(i + 1);
    }
    QuadGrid out{2, 99, {}};
    if (cells > 1) {
      assert(stage_transpose(source, source.ids.size() * sizeof(int) - 1, out) ==
             RefineResult::OverBudget);
      assert(out.side == 2 && out.uniform_id == 99 && out.ids.empty());
    }
    assert(stage_transpose(source, source.ids.size() * sizeof(int), out) ==
           RefineResult::Staged);
    if (cells > 1) {
      for (int y = 0; y < cells; ++y) {
        for (int x = 0; x < cells; ++x) {
          assert(out.ids[y * cells + x] == source.ids[x * cells + y]);
        }
      }
      assert(stage_transpose(out, source.ids.size() * sizeof(int), out) ==
             RefineResult::Staged);
      assert(out.ids == source.ids);
    }
    QuadGrid uniform{cells + 1, 7, {}};
    assert(stage_transpose(uniform, 0, out) == RefineResult::Staged);
    assert(out.ids.empty() && out.uniform_id == 7 && out.side == cells + 1);
    source.ids[0] = 0;
    assert(stage_transpose(source, 0, out) == RefineResult::Invalid);
    assert(out.uniform_id == 7 && out.ids.empty());
  }
  std::printf("FACESETS_V18_QUAD_TRANSPOSE_PASS levels=8\n");
}

static void test_checked_exchange_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  std::vector<QuadGrid> live = {{3, 1, {1,2,3,4}}, {3, 5, {}}};
  std::vector<GridDelta> delta = {{0, {3, 9, {}}}, {1, {3, 8, {}}}};
  const size_t budget = live[0].ids.capacity() * sizeof(int);
  assert(!exchange_edits_checked(live, delta, 1, 2, budget));
  assert(!exchange_edits_checked(live, delta, 1, 1, budget - 1));
  auto invalid = delta;
  invalid[1].grid = 0;
  assert(!exchange_edits_checked(live, invalid, 1, 1, budget));
  invalid = delta;
  invalid[1].replacement.side = 5;
  assert(!exchange_edits_checked(live, invalid, 1, 1, budget));
  assert(live[0].ids == std::vector<int>({1,2,3,4}));
  assert(live[1].uniform_id == 5 && delta[0].replacement.uniform_id == 9);
  assert(exchange_edits_checked(live, delta, 1, 1, budget));
  assert(live[0].ids.empty() && live[0].uniform_id == 9 && live[1].uniform_id == 8);
  assert(exchange_edits_checked(live, delta, 1, 1, budget));
  assert(live[0].ids == std::vector<int>({1,2,3,4}) && live[1].uniform_id == 5);
  assert(exchange_edits_checked(live, delta, 1, 1, budget));
  assert(live[0].uniform_id == 9 && live[1].uniform_id == 8);
  std::printf("FACESETS_V18_CHECKED_EXCHANGE_PASS\n");
}

static void test_ordered_binding_v18()
{
  using namespace blender::bke::facesets_quad_v18;
  std::vector<QuadGrid> live = {{3, 1, {}}, {3, 2, {}}};
  std::vector<GridDelta> delta = {{0, {3, 9, {}}}};
  assert(!exchange_edits_bound(live, delta, {11,12}, {12,11}, 0));
  assert(!exchange_edits_bound(live, delta, {11,11}, {11,11}, 0));
  assert(!exchange_edits_bound(live, delta, {0,12}, {0,12}, 0));
  assert(!exchange_edits_bound(live, delta, {11}, {11}, 0));
  assert(live[0].uniform_id == 1 && delta[0].replacement.uniform_id == 9);
  assert(exchange_edits_bound(live, delta, {11,12}, {11,12}, 0));
  assert(live[0].uniform_id == 9 && live[1].uniform_id == 2);
  assert(exchange_edits_bound(live, delta, {11,12}, {11,12}, 0));
  assert(live[0].uniform_id == 1 && live[1].uniform_id == 2);
  std::printf("FACESETS_V18_ORDERED_BINDING_PASS\n");
}

static void test_sparse_quad_cell_undo()
{
  using namespace blender::bke::facesets_quad_v18;
  std::vector<QuadGrid> live = {{65, 1, std::vector<int>(4096, 1)},
                                {65, 2, std::vector<int>(4096, 2)}};
  std::vector<GridDelta> staged = {{0, live[0]}, {1, live[1]}};
  for (int i = 0; i < 32; ++i) {
    staged[0].replacement.ids[i * 67] = 3;
    staged[1].replacement.ids[i * 67 + 1] = 4;
  }
  std::vector<SparseCellDelta> delta;
  const size_t budget = 64 * sizeof(SparseCellDelta);
  assert(!stage_sparse_cell_undo(live, staged, budget - 1, delta));
  assert(delta.empty());
  assert(stage_sparse_cell_undo(live, staged, budget, delta));
  assert(delta.size() == 64);
  exchange_edits(live, staged);
  const auto after = live;
  assert(!exchange_sparse_cells_bound(live, delta, {11,12}, {12,11}));
  auto invalid = delta;
  invalid.back().cell = 4096;
  assert(!exchange_sparse_cells_bound(live, invalid, {11,12}, {11,12}));
  assert(live[0].ids == after[0].ids && live[1].ids == after[1].ids);
  auto duplicate = delta;
  duplicate.back() = duplicate[duplicate.size() - 2];
  assert(!exchange_sparse_cells_bound(live, duplicate, {11,12}, {11,12}));
  for (int i = 0; i < 16; ++i) {
    assert(exchange_sparse_cells_bound(live, delta, {11,12}, {11,12}));
    assert(live[0].ids == staged[0].replacement.ids);
    assert(live[1].ids == staged[1].replacement.ids);
    assert(exchange_sparse_cells_bound(live, delta, {11,12}, {11,12}));
    assert(live[0].ids == after[0].ids && live[1].ids == after[1].ids);
  }
  std::printf("FACESETS_V18_SPARSE_CELL_UNDO_PASS cells=64 cycles=16\n");
}

// T09: model the compact primitive stream, including skipped grids and coarse draws.
// This is a reference oracle, not a GPU backend test.
static void test_t09_primitive_pair_mapping()
{
  int cases = 0;
  for (int skip : {1, 2}) {
    for (unsigned hidden = 0; hidden < 256; ++hidden) {
      std::vector<std::array<int, 3>> triangles;
      std::vector<int> quad_ids;
      for (int grid = 0; grid < 2; ++grid) {
        for (int y = 0; y < 4; y += skip) {
          for (int x = 0; x < 4; x += skip) {
            const int cell = grid * 16 + y * 4 + x;
            if (hidden & (1u << (cell % 8))) continue;
            const int v0 = grid * 25 + y * 5 + x;
            const int v1 = v0 + skip;
            const int v3 = v0 + skip * 5;
            const int v2 = v3 + skip;
            triangles.push_back({v0, v2, v1});
            triangles.push_back({v0, v3, v2});
            quad_ids.push_back(cell + 1);
          }
        }
      }
      assert(triangles.size() == 2 * quad_ids.size());
      for (size_t p = 0; p < triangles.size(); ++p) {
        const int v = triangles[p][0];
        const int grid = v / 25;
        const int local = v % 25;
        const int expected = grid * 16 + (local / 5) * 4 + local % 5 + 1;
        assert(quad_ids[p / 2] == expected);
      }
      ++cases;
    }
  }
  std::printf("FACESETS_T09_PRIMITIVE_PAIR_REFERENCE_PASS cases=%d\n", cases);
}

static void test_t09_coarse_projection()
{
  int cases = 0;
  for (int side : {2, 3, 5, 9}) {
    for (int stride : {1, 2, 4, 8, 16, 32, 64}) {
      const int high = (side - 1) * stride + 1;
      for (int y = 0; y < high; ++y) {
        for (int x = 0; x < high; ++x) {
          const int i = facesets_t09_lift_index(x, y, side, stride);
          assert(i >= 0 && i < side * side);
          assert(std::abs(x - (i % side) * stride) * 2 <= stride);
          assert(std::abs(y - (i / side) * stride) * 2 <= stride);
          if (x % stride == 0 && y % stride == 0) {
            assert(i == y / stride * side + x / stride);
          }
          if (stride > 1 && x % stride == stride / 2) {
            assert(i % side == x / stride + 1);
          }
        }
      }
      ++cases;
    }
  }
  for (int fine = 1; fine <= 4; ++fine)
    for (int source = 1; source <= 4; ++source)
      for (int target = 1; target <= 4; ++target) {
        const int out = facesets_t09_lift_id(fine, source, target);
        assert(out == (fine == source ? target : fine));
        if (fine != source || target == source) assert(out == fine);
        ++cases;
      }
  std::printf("FACESETS_T09_COARSE_PROJECTION_PASS cases=%d\n", cases);
}

/* T10: compare the logical reader against an independent nested-loop
 * oracle for every dyadic level pairing through L8. GPU triangle IDs
 * are intentionally not inputs. Mixed is never a writable category. */
static void test_t10_logical_category_resolver()
{
  using namespace blender::bke::facesets_quad_v18;
  size_t cases = 0;
  for (int version : {0, 1}) {
    for (int master : {2,3,5,9,17,33,65,129}) {
      const int width = master - version;
      std::vector<int> values(width * width);
      for (int y = 0; y < width; ++y)
        for (int x = 0; x < width; ++x)
          values[y * width + x] = 1 + ((x / 3 + y / 5) % 4);
      const QuadGridView grid{master,0,values.data(),int(values.size())};
      for (int live : {2,3,5,9,17,33,65,129}) {
        if (live > master) continue;
        const int stride = (master - 1) / (live - 1);
        for (int y = 0; y < live - 1; ++y)
          for (int x = 0; x < live - 1; ++x) {
            const int anchor = values[y * stride * width + x * stride];
            bool mixed = false;
            const int extent = stride + (version == 0 ? 1 : 0);
            for (int dy = 0; dy < extent; ++dy)
              for (int dx = 0; dx < extent; ++dx)
                mixed |= values[(y * stride + dy) * width + x * stride + dx] != anchor;
            const auto v = resolve_live_category(version,grid,live,x,y);
            assert(v.preview_id == anchor);
            assert(v.region.kind == (mixed ? RegionKind::Mixed : RegionKind::Uniform));
            assert(v.authoritative_id() == (mixed ? 0 : anchor));
            ++cases;
          }
      }
      assert(resolve_live_category(version,{master,0,values.data(),int(values.size())-1},2,0,0).preview_id == 0);
      assert(resolve_live_category(version,grid,master,master-1,0).preview_id == 0);
      assert(resolve_live_category(version,{master,7,nullptr,0},2,0,0).authoritative_id() == 7);
    }
  }
  for (int a=0;a<4;++a) for (int b=0;b<4;++b)
    for (int c=0;c<4;++c) for (int d=0;d<4;++d) {
      const int values[] = {a,b,c,d};
      const auto v=resolve_live_category(0,{2,0,values,4},2,0,0);
      const bool invalid = a==0 || b==0 || c==0 || d==0;
      const bool mixed = a!=b || a!=c || a!=d;
      assert(v.region.kind == (invalid ? RegionKind::Invalid : mixed ? RegionKind::Mixed : RegionKind::Uniform));
      assert(v.preview_id == (invalid ? 0 : a));
      assert(v.authoritative_id() == (invalid || mixed ? 0 : a));
      ++cases;
    }
  assert(resolve_live_category(-1,{2,1,nullptr,0},2,0,0).preview_id==0);
  assert(resolve_live_category(1,{4,1,nullptr,0},2,0,0).preview_id==0);
  std::printf("FACESETS_T10_LOGICAL_CATEGORY_PASS cases=%zu\n",cases);
}

static void test_t11_ccg_grain()
{
  using blender::bke::subdiv_ccg_t11::scalar_face_grain;
  int cases=0;
  for (int faces : {1,2,8,64,1536,10000,1000000})
    for (int corners : {3,4,8})
      for (int area : {4,9,289,1089,4225,16641,66049})
        for (int threads : {1,2,4,8,16,32,64,128}) {
          const int grain=scalar_face_grain(faces,faces*corners,area,threads);
          assert(grain>=1 && grain<=1024);
          if(faces<=1 || area<1024 || threads<=1) assert(grain==1024);
          else {
            assert(grain<=std::max(1,faces/(4*threads)));
            if(grain>1) assert(int64_t(grain)*corners*area<=131072);
          }
          ++cases;
        }
  const int largest=std::numeric_limits<int>::max();
  assert(scalar_face_grain(largest,largest,largest,largest)==1);
  assert(scalar_face_grain(0,0,0,0)==1024);
  assert(scalar_face_grain(9,8,4225,16)==1024);
  std::printf("CCG_T11_GRAIN_REFERENCE_PASS cases=%d\n",cases);
}

/* Shared Point/Cell staging checked against independent integer ownership,
 * protected-site and category replacement oracle. Exercise every level
 * pairing through L8 with a patterned mixed source and both command policies. */
static void test_t10_shared_transactions()
{
  namespace shared = blender::bke::facesets_shared;
  using blender::bke::facesets_quad_v18::dense_storage_count;
  int cases=0;
  size_t checked_sites=0;
  for (int version : {0,1}) {
    for (int master : {2,3,5,9,17,33,65,129}) {
      const int width=master-version;
      const int count=width*width;
      for (int live_side : {2,3,5,9,17,33,65,129}) {
        if(live_side>master) continue;
        const int live_width=live_side-version;
        const int stride=(master-1)/(live_side-1);
        for (int kind : {0,1,2}) {
          shared::Grid original{version,master,1,{}};
          if(kind) {
            original.ids.resize(count);
            for(int i=0;i<count;++i) original.ids[i]=1+(i%3);
          }
          std::vector<shared::Command> commands(live_width*live_width);
          for(int i=0;i<int(commands.size());++i) {
            commands[i]=i%3==0?shared::Command{0,7}:i%3==1?shared::Command{2,8}:shared::Command{};
          }
          std::vector<uint8_t> protection(count);
          if(kind==2) for(int i=0;i<count;++i) protection[i]=(i%5==0);
          const shared::Request req{0,live_side,commands.data(),int(commands.size()),
                                    protection.data(),count,shared::Protection::Skip};
          std::vector<int> expected(count);
          size_t changed=0;
          for(int y=0;y<width;++y) for(int x=0;x<width;++x) {
            const int i=y*width+x;
            const int before=kind?1+i%3:1;
            // Independent nearest search (tie to larger) for point owners;
            // floor division for exclusive cell parent ownership.
            auto owner=[&](int a){
              if(version==1) return a/stride;
              int best=0;
              for(int j=1;j<live_side;++j)
                if(std::abs(a-j*stride)<=std::abs(a-best*stride)) best=j;
              return best;
            };
            const int k=owner(y)*live_width+owner(x);
            int after=before;
            if(!protection[i]) {
              if(k%3==0) after=7;
              else if(k%3==1&&before==2) after=8;
            }
            expected[i]=after;
            changed+=before!=after;
          }
          shared::Delta delta;
          auto result=shared::stage_grid(original,req,size_t(count)*sizeof(int),delta);
          assert(result==(changed?shared::Result::Staged:shared::Result::Unchanged));
          if(changed) {
            assert(delta.changed_sites==changed);
            for(int i=0;i<count;++i) assert(shared::value_at(delta.replacement,i)==expected[i]);
            assert(shared::stage_grid(original,req,size_t(count)*sizeof(int)-1,delta)==shared::Result::OverBudget);
            for(int i=0;i<count;++i) assert(shared::value_at(delta.replacement,i)==expected[i]);
          }
          std::vector<shared::Grid> master_grids{original,original};
          const std::vector<int> binding{13,47};
          uint64_t revision=9;
          shared::Request second=req; second.grid=1;
          shared::Transaction tx;
          if(changed) {
            const size_t budget=size_t(count)*sizeof(int)*2;
            assert(shared::stage_transaction(master_grids,binding,revision,{req,second},budget-1,tx)==shared::Result::OverBudget);
            assert(tx.deltas.empty());
            assert(shared::stage_transaction(master_grids,binding,revision,{second,req},budget,tx)==shared::Result::Staged);
            assert(tx.deltas.size()==2 && tx.deltas[0].grid==0 && tx.deltas[1].grid==1);
            assert(!shared::exchange_transaction(master_grids,{47,13},revision,tx));
            assert(revision==9 && master_grids[0].ids==original.ids && master_grids[1].ids==original.ids);
            uint64_t stale=revision+1;
            assert(!shared::exchange_transaction(master_grids,binding,stale,tx));
            for(int cycle=0;cycle<2;++cycle) {
              assert(shared::exchange_transaction(master_grids,binding,revision,tx));
              for(const auto &grid:master_grids)
                for(int i=0;i<count;++i) assert(shared::value_at(grid,i)==expected[i]);
              assert(shared::exchange_transaction(master_grids,binding,revision,tx));
              for(const auto &grid:master_grids)
                assert(grid.ids==original.ids && grid.uniform_id==original.uniform_id);
            }
            assert(shared::stage_transaction(master_grids,binding,revision,{req,req},budget,tx)==shared::Result::Invalid);
            assert(shared::stage_transaction(master_grids,{13,13},revision,{req,second},budget,tx)==shared::Result::Invalid);
          }
          if(kind==2) {
            shared::Request strict=req; strict.protection=shared::Protection::Refuse;
            assert(shared::stage_grid(original,strict,size_t(count)*sizeof(int),delta)==shared::Result::Protected);
          }
          checked_sites+=size_t(count);
          ++cases;
        }
      }
    }
  }
  // An invalid second request may never publish the first staged grid.
  std::vector<shared::Grid> live{{1,3,1,{}},{1,3,2,{}}};
  const std::vector<int> binding{1,2};
  shared::Command paint{0,9}, invalid{-1,4};
  shared::Request a{0,2,&paint,1,nullptr,0}, b{1,2,&invalid,1,nullptr,0};
  shared::Transaction tx;
  assert(shared::stage_transaction(live,binding,1,{a,b},128,tx)==shared::Result::Invalid);
  assert(tx.deltas.empty() && live[0].uniform_id==1 && live[1].uniform_id==2);
  assert(shared::stage_transaction(live,binding,1,{a},128,tx)==shared::Result::Staged);
  const auto saved=tx.deltas[0].replacement.uniform_id;
  assert(shared::stage_transaction(live,binding,1,{a,b},128,tx)==shared::Result::Invalid);
  assert(tx.deltas.size()==1 && tx.deltas[0].replacement.uniform_id==saved);
  std::printf("FACESETS_T10_SHARED_TRANSACTION_PASS cases=%d sites=%zu\n",cases,checked_sites);
}

/* T12 tests the common notification and publication contract with
 * heterogeneous owners, not the native Blender data layout. */
static void test_shared_multires_channels()
{
  namespace mc = blender::bke::multires_changes;
  namespace mt = blender::bke::multires_transaction;
  using mc::Channel;
  using mc::bit;
  int cases=0;
  for (mc::ChannelMask changed=0; changed<=mc::all_channels; ++changed) {
    for (mc::ChannelMask read=0; read<=mc::all_channels; ++read) {
      mc::Revisions before, after;
      assert(after.notify(changed));
      const bool topology=(changed & bit(Channel::Topology))!=0;
      const auto expanded=topology?mc::all_channels:changed;
      assert(before.matches(after,read)==(read!=0 && !topology && !(changed&read)));
      for(size_t i=0;i<mc::channel_count;++i)
        assert(after.channel[i]==unsigned((expanded>>i)&1));
      ++cases;
    }
  }
  assert(mc::footprint(false,0)==mc::Footprint::None);
  assert(mc::footprint(true,0)==mc::Footprint::Full);
  assert(mc::footprint(true,7)==mc::Footprint::Subset);
  mc::Revisions exhausted;
  exhausted.channel[size_t(Channel::Colors)]=std::numeric_limits<uint64_t>::max();
  assert(!exhausted.notify(bit(Channel::Colors)|bit(Channel::Masks)));
  assert(exhausted.exhausted && exhausted.channel[size_t(Channel::Masks)]==0);
  assert(!exhausted.matches(exhausted,bit(Channel::Masks)));
  mc::Revisions normal;
  assert(!normal.notify(mc::all_channels+1) && !normal.exhausted);

  const auto writes=bit(Channel::Positions)|bit(Channel::Colors)|bit(Channel::Masks)|
                    bit(Channel::FaceSets)|bit(Channel::Visibility);
  using Vec3=std::array<float,3>;
  using RGBA=std::array<float,4>;
  struct Payload {
    std::vector<Vec3> positions{{{1,2,3}}};
    std::vector<RGBA> colors{{{1,0,0,1}}};
    std::vector<float> masks{0.25f};
    std::vector<int> facesets{7};
    std::vector<uint8_t> visibility{0};
    bool operator==(const Payload &p) const {
      return positions==p.positions && colors==p.colors && masks==p.masks &&
             facesets==p.facesets && visibility==p.visibility;
    }
  };
  const Payload baseline;
  Payload target=baseline;
  target.positions[0]={3,2,1}; target.colors[0]={0,1,0,1};
  target.masks[0]=0.5f; target.facesets[0]=9; target.visibility[0]=1;
  constexpr size_t budget=sizeof(Vec3)+sizeof(RGBA)+sizeof(float)+sizeof(int)+sizeof(uint8_t);
  const Channel channels[]={Channel::Positions,Channel::Colors,Channel::Masks,
                            Channel::FaceSets,Channel::Visibility};
  const size_t widths[]={sizeof(Vec3),sizeof(RGBA),sizeof(float),sizeof(int),sizeof(uint8_t)};
  for(int failure=-1;failure<5;++failure) {
    Payload live=baseline, staged=target;
    mc::Revisions revisions;
    mt::ChannelPlan plan(budget,42,revisions,writes,0);
    for(int i=0;i<5;++i) {
      assert(plan.reserve(channels[i],1,widths[i]));
      if(i==failure) { assert(!plan.prepared(channels[i],false)); break; }
      assert(plan.prepared(channels[i],true));
    }
    const bool ready=plan.seal(42,revisions,true);
    assert(ready==(failure<0));
    int calls=0;
    auto exchange=[&]() noexcept {
      ++calls;
      live.positions.swap(staged.positions); live.colors.swap(staged.colors);
      live.masks.swap(staged.masks); live.facesets.swap(staged.facesets);
      live.visibility.swap(staged.visibility);
    };
    assert(plan.publish(42,revisions,exchange)==ready);
    assert(calls==int(ready) && live==(ready?target:baseline));
    assert(!plan.publish(42,revisions,exchange));
    assert(revisions.channel[size_t(Channel::Topology)]==0);
    for(Channel ch:channels) assert(revisions.channel[size_t(ch)]==unsigned(ready));
    ++cases;
  }
  // Dependencies include protection and topology, even for one writer.
  for(int fault=0;fault<5;++fault) {
    mc::Revisions rev;
    mt::ChannelPlan plan(16,123,rev,bit(Channel::Colors),bit(Channel::Masks)|bit(Channel::Visibility));
    assert(plan.reserve(Channel::Colors,1,16));
    assert(plan.prepared(Channel::Colors,true));
    assert(plan.seal(123,rev,true));
    if(fault==0) assert(rev.notify(bit(Channel::Masks)));
    if(fault==1) assert(rev.notify(bit(Channel::Visibility)));
    if(fault==2) assert(rev.notify(bit(Channel::Topology)));
    if(fault==3) assert(rev.notify(bit(Channel::Positions))); // unrelated
    int calls=0;
    const bool ok=plan.publish(fault==4?124:123,rev,[&]() noexcept { ++calls; });
    assert(ok==(fault==3) && calls==int(ok));
    ++cases;
  }
  mt::ChannelPlan too_small(budget-1,42,normal,writes,0);
  for(int i=0;i<5;++i) {
    const bool ok=too_small.reserve(channels[i],1,widths[i]);
    assert(ok==(i!=4));
    if(ok) assert(too_small.prepared(channels[i],true));
  }
  assert(!too_small.seal(42,normal,true));
  mt::ChannelPlan topology(0,42,normal,bit(Channel::Topology),0);
  assert(topology.state()==mt::State::Aborted);
  mt::ChannelPlan all(0,42,normal,mc::all_channels,0);
  for(Channel ch:channels) assert(all.prepared(ch,true));
  assert(!all.seal(42,normal,true)); // missing topology
  std::printf("SHARED_MULTIRES_CHANNELS_PASS cases=%d\n",cases);
}

static void test_multires_owner_registry()
{
  namespace own = blender::bke::multires_owner;
  namespace mc = blender::bke::multires_changes;
  using mc::Channel;
  using own::Layout;
  size_t cases=0;
  for (mc::ChannelMask mask=0;mask<=mc::all_channels;++mask) {
    own::Ledger owner;
    assert(!owner.bind({0,2,3}));
    assert(owner.bind({1,2,3}));
    const auto epoch=owner.epoch();
    assert(epoch && owner.bind({1,2,3}) && owner.epoch()==epoch);
    mc::Revisions view;
    assert(owner.attach(view));
    const auto first=owner.view();
    const auto before=owner.notifications();
    assert(view.notify(mask));
    assert(owner.observe(first,view));
    const auto after=owner.notifications();
    for(size_t i=0;i<mc::channel_count;++i)
      assert(after.channel[i]==before.channel[i]+unsigned((mc::dependency_closure(mask)>>i)&1));
    assert(owner.observe(first,view));
    assert(owner.notifications().channel==after.channel);
    owner.retire();
    assert(!owner.view() && owner.epoch()==epoch);
    assert(!owner.observe(first,view));
    assert(owner.attach({}));
    assert(owner.view()!=first && owner.epoch()==epoch);
    for(size_t i=0;i<mc::channel_count;++i)
      assert(owner.notifications().channel[i]==after.channel[i]+2);
    assert(!owner.observe(first,view));
    assert(owner.bind({1,9,3}) && owner.epoch()!=epoch && !owner.view());
    assert(owner.notifications().channel==mc::Revisions{}.channel);
    ++cases;
  }
  own::Ledger stale;
  assert(stale.bind({2,3,4}));
  mc::Revisions v;
  assert(v.notify(mc::bit(Channel::Masks)));
  assert(stale.attach(v));
  assert(!stale.observe(stale.view(),{}));
  assert(stale.notifications().exhausted);
  // All channels, both schemas, implicit and materialized at all supported levels.
  for(int level=1;level<=13;++level) {
    const uint64_t side=(uint64_t(1)<<(level-1))+1;
    const uint64_t points=side*side,cells=(side-1)*(side-1);
    for(bool dense:{false,true}) {
      own::Inventory inventory;
      const own::Descriptor valid[]={
        {Channel::Positions,Layout::Points,level,points,dense?points*12:0,dense},
        {Channel::Colors,Layout::Points,level,points,dense?points*16:0,dense},
        {Channel::Masks,Layout::Points,level,points,dense?points*4:0,dense},
        {Channel::FaceSets,Layout::Points,level,points,dense?points*sizeof(int):0,dense},
        {Channel::FaceSets,Layout::Cells,level,cells,dense?cells*sizeof(int):0,dense},
        {Channel::Visibility,Layout::PointBits,level,points,dense?(points+7)/8:0,dense}};
      for(auto d:valid) {
        assert(inventory.add(d));
        const auto bytes=inventory.bytes;
        const auto descriptors=inventory.descriptors;
        ++d.sites;
        assert(!inventory.add(d));
        assert(inventory.bytes==bytes && inventory.descriptors==descriptors);
        --d.sites; ++d.bytes;
        assert(!inventory.add(d));
        assert(inventory.bytes==bytes && inventory.descriptors==descriptors);
        ++cases;
      }
      assert(inventory.rejected==12);
      assert(inventory.descriptors[size_t(Channel::FaceSets)]==2);
      assert(inventory.materialized[size_t(Channel::Positions)]==unsigned(dense));
      assert(!inventory.add({Channel::Colors,Layout::Cells,level,cells,0,false}));
      assert(!inventory.add({Channel::Masks,Layout::Opaque,level,points,0,false}));
    }
  }
  own::Inventory inventory;
  assert(inventory.add({Channel::Positions,Layout::Vertices,0,9,108,true}));
  assert(inventory.add({Channel::FaceSets,Layout::Polygons,0,4,0,false}));
  assert(!inventory.add({Channel::Positions,Layout::Vertices,1,9,108,true}));
  assert(!inventory.add({Channel::Colors,Layout(255),7,4225,0,false}));
  assert(!inventory.add({Channel::Topology,Layout::Points,7,4225,0,false}));
  assert(!inventory.add({Channel::Positions,Layout::Vertices,0,UINT64_MAX,0,true}));
  inventory.bytes[size_t(Channel::Positions)]=UINT64_MAX;
  assert(!inventory.add({Channel::Positions,Layout::Vertices,0,1,12,true}));
  std::printf("SHARED_MULTIRES_OWNER_PASS cases=%zu\n",cases);
}


#include "../../../source/blender/blenkernel/BKE_multires_payload_shadow.hh"

static void test_t123_t103_payload_shadow()
{
  namespace mp = blender::bke::multires_payload;
  namespace fs = blender::bke::facesets_shared;
  namespace own = blender::bke::multires_owner;
  namespace mc = blender::bke::multires_changes;
  using mc::Channel;
  size_t cases = 0;
  for (mc::ChannelMask coverage = 0; coverage <= mc::all_channels; ++coverage) {
    mp::MutationLedger ledger(own::allocate_epoch(), coverage);
    const auto a = ledger.register_payload(Channel::FaceSets);
    const auto m = ledger.register_payload(Channel::Masks);
    const auto c1 = ledger.register_payload(Channel::Colors);
    const auto c2 = ledger.register_payload(Channel::Colors);
    assert(c1.payload && c2.payload && c1.payload != c2.payload);
    assert(ledger.record_committed(c1) && !ledger.current(c1) && ledger.current(c2));
    std::vector<fs::Grid> grids = {{1, 5, 1, {}}, {1, 5, 2, {}}};
    const std::vector<int> binding = {101, 202};
    const fs::Command commands[] = {{1,3}, {0,0}, {0,0}, {0,0}};
    uint8_t protection[16] = {};
    protection[0] = 1;
    const std::vector<fs::Request> req = {{0,3,commands,4,protection,16,fs::Protection::Skip}};
    mp::QuadShadow shadow;
    const bool covered = (coverage & mp::quad_dependencies) == mp::quad_dependencies;
    const auto attempt = [&](size_t budget, bool orientation, bool protected_ok,
                             const std::vector<int> &observed) {
      return shadow.stage(ledger,a,grids,binding,observed,orientation,protected_ok,req,budget);
    };
    assert(attempt(64,true,true,{202,101}) == fs::Result::Invalid);
    assert(attempt(64,false,true,binding) == fs::Result::Invalid);
    assert(attempt(64,true,false,binding) == fs::Result::Invalid);
    assert(attempt(63,true,true,binding) ==
           (covered ? fs::Result::OverBudget : fs::Result::Invalid));
    assert(attempt(64,true,true,binding) ==
           (covered ? fs::Result::Staged : fs::Result::Invalid));
    assert(shadow.current(ledger) == covered);
    assert(grids[0].ids.empty() && grids[0].uniform_id == 1 && grids[1].uniform_id == 2);
    if (covered) {
      assert(shadow.bytes() == 64 && shadow.deltas().size() == 1);
      const auto &d = shadow.deltas().front();
      assert(d.changed_sites == 3 && d.replacement.ids[0] == 1 &&
             d.replacement.ids[1] == 3 && d.replacement.ids[4] == 3 &&
             d.replacement.ids[5] == 3 && d.replacement.ids[2] == 1);
      assert(attempt(63,true,true,binding) == fs::Result::OverBudget);
      assert(!shadow.current(ledger) && shadow.deltas().empty() && shadow.bytes() == 0);
      assert(attempt(64,true,true,binding) == fs::Result::Staged);
      assert(ledger.record_committed(c2) && shadow.current(ledger));
      assert(ledger.record_committed(m) && !shadow.current(ledger));
    }
    assert(ledger.retire(a) && !ledger.current(a));
    const auto replacement = ledger.register_payload(Channel::FaceSets);
    assert(replacement.payload != a.payload && !ledger.current(a));
    assert(!ledger.record_committed(a)); // Unknown actual commit: revoke coverage.
    assert(!ledger.current(replacement) && !ledger.covered(mp::quad_dependencies));
    assert(!shadow.current(ledger));
    ++cases;
  }
  std::printf("T123_T103_PAYLOAD_SHADOW_PASS cases=%zu\\n",cases);
}


static void test_t123_revision_axes()
{
  namespace mp = blender::bke::multires_payload;
  namespace own = blender::bke::multires_owner;
  namespace mc = blender::bke::multires_changes;
  size_t cases = 0;
  for (size_t channel = 0; channel < size_t(mc::Channel::Topology); ++channel) {
    for (mp::Axes axes = 1; axes <= mp::all_axes; ++axes) {
      mp::MutationLedger ledger(own::allocate_epoch(), mc::all_channels);
      const auto a = ledger.register_payload(mc::Channel(channel));
      const auto b = ledger.register_payload(mc::Channel(channel));
      const auto before = ledger.revisions();
      const auto before_axes = ledger.axis_revisions();
      assert(ledger.confirm_noop(a));
      assert(ledger.revisions().channel == before.channel);
      assert(ledger.record_committed(a, axes));
      const auto after = ledger.lookup(a.payload);
      assert(after.owner == a.owner && after.payload == a.payload);
      assert(after.generation == a.generation + bool(axes & mp::Content));
      assert(after.storage == a.storage + bool(axes & mp::Storage));
      assert(after.metadata == a.metadata + bool(axes & mp::Metadata));
      assert(ledger.current(b) && ledger.current(after) && !ledger.current(a));
      assert(ledger.revisions().channel[channel] == before.channel[channel]+1);
      for (size_t i = 0; i < 3; ++i) {
        assert(ledger.axis_revisions()[i].channel[channel] ==
               before_axes[i].channel[channel] + bool(axes & (1u << i)));
        assert(ledger.current(a, mp::Axes(1u << i)) == !(axes & (1u << i)));
      }
      assert(!ledger.current(a, 0) && !ledger.current(a, 8));
      assert(ledger.retire(after) && !ledger.current(after));
      const auto replacement = ledger.register_payload(mc::Channel(channel));
      assert(replacement.payload != a.payload);
      ledger.invalidate_unknown();
      assert(!ledger.current(b) && !ledger.current(replacement));
      ++cases;
    }
  }
  mp::MutationLedger unknown(own::allocate_epoch(), mc::all_channels);
  const auto a = unknown.register_payload(mc::Channel::Masks);
  assert(!unknown.record_committed(a, 0));
  assert(!unknown.current(a) && !unknown.covered(mc::bit(mc::Channel::Masks)));
  std::printf("T123_REVISION_AXES_PASS cases=%zu\\n",cases);
}


#include "../../../source/blender/blenkernel/BKE_multires_writer_scope.hh"
static void test_t12_writer_scope()
{
  namespace mp = blender::bke::multires_payload;
  namespace own = blender::bke::multires_owner;
  namespace mc = blender::bke::multires_changes;
  using O = mp::WriterOutcome;
  size_t cases = 0;
  for (mp::Axes axes = 1; axes <= mp::all_axes; ++axes) {
    for (bool success : {false,true}) {
      mp::MutationLedger ledger(own::allocate_epoch(),mc::all_channels);
      const auto a = ledger.register_payload(mc::Channel::Masks);
      mp::WriterScope writer(ledger,a);
      assert(writer.enter());
      writer.note(axes);
      assert(writer.finish(success) == (success ? O::Committed : O::Unknown));
      assert(!ledger.current(a));
      assert(ledger.covered(mc::bit(mc::Channel::Masks)) == success);
      assert(writer.finish(true) == O::Invalid);
      ++cases;
    }
  }
  mp::MutationLedger ledger(own::allocate_epoch(),mc::all_channels);
  const auto a = ledger.register_payload(mc::Channel::Masks);
  { mp::WriterScope w(ledger,a); assert(w.finish(false) == O::Rejected); }
  { mp::WriterScope w(ledger,a); assert(w.enter()); assert(w.finish(true)==O::Unchanged); }
  assert(ledger.current(a));
  { mp::WriterScope w(ledger,a); assert(w.enter()); w.note(mp::Storage); }
  assert(!ledger.current(a) && !ledger.covered(mc::bit(mc::Channel::Masks)));
  mp::MutationLedger stale(own::allocate_epoch(),mc::all_channels);
  const auto s = stale.register_payload(mc::Channel::Masks);
  mp::WriterScope w(stale,s);
  assert(w.enter()); assert(stale.record_committed(s)); assert(w.finish(true)==O::Unknown);
  assert(!stale.covered(mc::bit(mc::Channel::Masks)));
  std::printf("T12_WRITER_SCOPE_PASS cases=%zu\n",cases+4);
}


#include "../../../source/blender/blenkernel/BKE_sculpt_facesets_native_shadow.hh"
static void test_t12_native_quad_shadow()
{
  namespace bridge = blender::bke::facesets_native_shadow;
  namespace quad = blender::bke::facesets_quad_v18;
  namespace fs = blender::bke::facesets_shared;
  size_t cases = 0;
  for (int side : {2,3,5,9,17,33,65,129}) {
    for (int live=2; live<=side; live=(live-1)*2+1) {
      quad::QuadGrid imported;
      imported.side = side;
      imported.uniform_id = 1;
      const std::vector<quad::QuadFootprint> selected{{0,0,1}};
      const int count=(side-1)*(side-1);
      const size_t budget=size_t(count)*sizeof(int);
      fs::Transaction staged;
      assert(bridge::stage(imported,101,live,selected,2,budget-1,staged)==fs::Result::OverBudget);
      assert(staged.deltas.empty());
      assert(bridge::stage(imported,101,live,selected,2,budget,staged)==fs::Result::Staged);
      assert(staged.deltas.size()==1 && imported.ids.empty() && imported.uniform_id==1);
      const int stride=(side-1)/(live-1);
      assert(staged.deltas[0].changed_sites==size_t(stride)*stride);
      for (int y=0;y<side-1;++y) for (int x=0;x<side-1;++x) {
        assert(fs::value_at(staged.deltas[0].replacement,y*(side-1)+x)==
               (y<stride && x<stride ? 2 : 1));
      }
      assert(bridge::stage(imported,101,live,selected,1,budget,staged)==fs::Result::Unchanged);
      assert(bridge::stage(imported,0,live,selected,2,budget,staged)==fs::Result::Invalid);
      ++cases;
    }
  }
  std::printf("T12_NATIVE_QUAD_SHADOW_REFERENCE_PASS cases=%zu\n",cases);
}

int main()
{
  test_t12_native_quad_shadow();
  test_t12_writer_scope();
  test_t123_revision_axes();
  test_t123_t103_payload_shadow();
  test_multires_owner_registry();
  test_shared_multires_channels();
  test_t10_shared_transactions();
  test_t11_ccg_grain();
  test_t10_logical_category_resolver();
  test_t09_coarse_projection();
  test_t09_primitive_pair_mapping();
  assert(facesets_t09_drag_steps(100, 100) == 0);
  assert(facesets_t09_drag_steps(100, 111) == 0);
  assert(facesets_t09_drag_steps(100, 112) == 1);
  assert(facesets_t09_drag_steps(100, 88) == 1);
  assert(facesets_t09_drag_steps(100, 148) == 4);
  assert(facesets_t09_drag_steps(100, 124) == 2);
  assert(facesets_t09_drag_steps(std::numeric_limits<int>::min(),
                                std::numeric_limits<int>::max()) == 16);
  std::printf("FACESETS_T09_DRAG_STEPS_PASS cases=7\n");

  test_sparse_quad_cell_undo();
  test_ordered_binding_v18();
  test_checked_exchange_v18();
  test_quad_transpose_v18();
  test_master_refinement_v18();
  test_fix04_protection_import();
  test_quad_writer_fix04();
  test_native_sweep_math_v18();
  test_swept_selection_v18();
  test_quad_adjacency_v18();
  test_quad_edit_v18();
  test_quad_domain_v18();
  test_quad_region_summary_v18();
  // Exhaustively check four cardinal neighbors, including absent/invalid IDs.
  int combinations = 0;
  for (int current = 1; current <= 3; ++current) {
    for (int a = 0; a <= 3; ++a) for (int b = 0; b <= 3; ++b)
      for (int c = 0; c <= 3; ++c) for (int d = 0; d <= 3; ++d) {
        std::array<int,4> n{a,b,c,d};
        const int yes = int(std::count(n.begin(),n.end(),2));
        const int one = int(std::count(n.begin(),n.end(),1));
        const int three = int(std::count(n.begin(),n.end(),3));
        const int no = one + three;
        int expected = current;
        if (current != 2 && yes > no) expected = 2;
        if (current == 2 && no > yes) expected = one >= three ? 1 : 3;
        assert(facesets_v17_smooth_id(current,2,n.data(),4)==expected);
        std::reverse(n.begin(),n.end());
        assert(facesets_v17_smooth_id(current,2,n.data(),4)==expected);
        ++combinations;
      }
  }
  assert(facesets_v17_smooth_id(2,2,nullptr,0)==2);
  assert(facesets_v17_smooth_id(0,2,nullptr,0)==0);
  constexpr int area = 65*65;
  const int allocations_before_snapshot = Allocation::allocations;
  Grid live[3];
  live[1].ids = Allocation::allocate(area);
  live[1].totid = area;
  std::fill_n(live[1].ids,area,2);
  live[1].ids[17] = 3;
  {
    Snapshot snapshot;
    snapshot.grids.resize(3);
    for (int i=0;i<3;++i) snapshot.capture(i,live[i]);
    assert(Allocation::allocations - allocations_before_snapshot == 2); // One live dense + one dense snapshot.
    assert(snapshot.grids[0].ids==nullptr && snapshot.grids[2].ids==nullptr);
    const auto captured = snapshot.memory_bytes();
    live[0].ids = Allocation::allocate(area);
    live[0].totid = area;
    std::fill_n(live[0].ids,area,4);
    Allocation::free(live[1].ids);
    live[1].ids=nullptr; live[1].totid=0; live[1].uniform_id=5;
    live[2].ids = Allocation::allocate(area);
    live[2].totid = area;
    std::fill_n(live[2].ids,area,6);
    const int allocations = Allocation::allocations;
    for (int iteration=0; iteration<16; ++iteration) {
      for (int i=0;i<3;++i) snapshot.exchange(i,live[i]);
      assert(live[0].ids==nullptr && live[0].uniform_id==1);
      assert(live[1].ids && live[1].ids[17]==3 && live[1].ids[0]==2);
      assert(live[2].ids==nullptr);
      assert(snapshot.memory_bytes()==captured+area*sizeof(int));
      for (int i=0;i<3;++i) snapshot.exchange(i,live[i]);
      assert(live[0].ids && live[0].ids[0]==4);
      assert(live[1].ids==nullptr && live[1].uniform_id==5);
      assert(live[2].ids && live[2].ids[0]==6);
      assert(snapshot.memory_bytes()==captured);
      assert(Allocation::allocations==allocations);
    }
  }
  for (auto &grid:live) if(grid.ids) Allocation::free(grid.ids);
  assert(Allocation::live==0);
  std::printf("FACESETS_V17_REFERENCE_PASS smoothing_cases=%d undo_redo=16\n",combinations);
}
