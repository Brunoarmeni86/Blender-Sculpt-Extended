/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_journal_observation.hh"

#include <cassert>
#include <cstdio>

using namespace blender::bke::multires_journal;

static Scope initial()
{
  return {1, 2, 1, 7, 6144, 4225};
}

static Observation clean()
{
  Observation value;
  assert(value.boundary(initial(), Boundary::IndependentlyVerifiedCleanBinding));
  return value;
}

static void test_unknown_attach()
{
  Observation value;
  value.attach_unknown(initial());
  value.observe(initial(), Writer::Tracked);
  assert(value.coverage() == Coverage::Unknown);
}

static void test_tracked()
{
  auto value = clean();
  value.observe(initial(), Writer::Tracked);
  assert(value.coverage() == Coverage::Tracked);
}

static void test_sticky_unknown()
{
  auto value = clean();
  value.observe(initial(), Writer::Tracked);
  value.observe(initial(), Writer::Untracked);
  value.observe(initial(), Writer::Tracked);
  assert(value.coverage() == Coverage::Unknown);
}

static void test_derived_only()
{
  auto value = clean();
  value.observe(initial(), Writer::DerivedOnly);
  assert(value.coverage() == Coverage::Empty);
  value.observe(initial(), Writer::Unclassified);
  value.observe(initial(), Writer::DerivedOnly);
  assert(value.coverage() == Coverage::Unknown);
}

static void test_wrong_scope()
{
  auto value = clean();
  auto stale = initial();
  stale.view++;
  value.observe(stale, Writer::Tracked);
  value.observe(initial(), Writer::Tracked);
  assert(value.coverage() == Coverage::Invalid);
}

static void test_partial_does_not_clear()
{
  auto value = clean();
  value.observe(initial(), Writer::Untracked);
  assert(!value.boundary(initial(), Boundary::PartialOrFailed));
  assert(value.coverage() == Coverage::Unknown);
}

static void test_attribute_does_not_clear()
{
  auto value = clean();
  value.observe(initial(), Writer::Tracked);
  assert(!value.boundary(initial(), Boundary::AttributeOnly));
  assert(value.coverage() == Coverage::Tracked);
}

static void test_full_boundary()
{
  auto value = clean();
  value.observe(initial(), Writer::Untracked);
  auto next = initial();
  next.publication++;
  assert(value.boundary(next, Boundary::FullPositionPublication));
  assert(value.coverage() == Coverage::Empty);
  assert(value.scope() == next);
  value.observe(initial(), Writer::Tracked);
  assert(value.coverage() == Coverage::Invalid);
}

static void test_full_boundary_wrong_view()
{
  auto value = clean();
  auto next = initial();
  next.publication++;
  next.view++;
  assert(!value.boundary(next, Boundary::FullPositionPublication));
  assert(value.coverage() == Coverage::Invalid);
}

static void test_full_boundary_wrong_layout()
{
  auto value = clean();
  auto next = initial();
  next.publication++;
  next.area++;
  assert(!value.boundary(next, Boundary::FullPositionPublication));
  assert(value.coverage() == Coverage::Invalid);
}

static void test_full_boundary_skipped_epoch()
{
  auto value = clean();
  auto next = initial();
  next.publication += 2;
  assert(!value.boundary(next, Boundary::FullPositionPublication));
}

static void test_explicit_rebind()
{
  auto value = clean();
  value.invalidate();
  auto next = initial();
  next.view++;
  assert(value.boundary(next, Boundary::IndependentlyVerifiedCleanBinding));
  assert(value.coverage() == Coverage::Empty);
}

static void test_same_scope_rebind_rejected()
{
  auto value = clean();
  value.observe(initial(), Writer::Untracked);
  assert(!value.boundary(initial(), Boundary::IndependentlyVerifiedCleanBinding));
  assert(value.coverage() == Coverage::Invalid);
}

static void test_epoch_exhaustion()
{
  Observation value;
  auto scope = initial();
  scope.publication = std::numeric_limits<uint64_t>::max();
  assert(value.boundary(scope, Boundary::IndependentlyVerifiedCleanBinding));
  scope.publication = 1;
  assert(!value.boundary(scope, Boundary::FullPositionPublication));
  assert(value.coverage() == Coverage::Invalid);
}

static void test_invalid_scope()
{
  Observation value;
  auto scope = initial();
  scope.owner = 0;
  assert(!value.boundary(scope, Boundary::IndependentlyVerifiedCleanBinding));
  assert(value.coverage() == Coverage::Invalid);
}

static void test_runtime_before_bind()
{
  RuntimeObservation value;
  value.record(Writer::Tracked);
  value.record(Writer::Untracked);
  value.bind_unknown(initial());
  assert(value.tracked == 1 && value.untracked == 1);
  assert(value.observation.coverage() == Coverage::Unknown);
}

static void test_runtime_prebinding_invalidation()
{
  RuntimeObservation value;
  value.invalidate();
  value.bind_unknown(initial());
  assert(value.observation.coverage() == Coverage::Invalid);
}

static void test_runtime_stale_view()
{
  RuntimeObservation value;
  value.bind_unknown(initial());
  auto next = initial();
  next.view++;
  value.bind_unknown(next);
  value.record(Writer::Tracked);
  assert(value.invalidations == 1);
  assert(value.observation.coverage() == Coverage::Invalid);
}

static void test_runtime_counter_exhaustion()
{
  RuntimeObservation value;
  value.bind_unknown(initial());
  value.tracked = std::numeric_limits<uint64_t>::max();
  value.record(Writer::Tracked);
  assert(value.exhausted);
  assert(value.observation.coverage() == Coverage::Invalid);
}

int main()
{
  test_unknown_attach();
  test_tracked();
  test_sticky_unknown();
  test_derived_only();
  test_wrong_scope();
  test_partial_does_not_clear();
  test_attribute_does_not_clear();
  test_full_boundary();
  test_full_boundary_wrong_view();
  test_full_boundary_wrong_layout();
  test_full_boundary_skipped_epoch();
  test_explicit_rebind();
  test_same_scope_rebind_rejected();
  test_epoch_exhaustion();
  test_invalid_scope();
  test_runtime_before_bind();
  test_runtime_prebinding_invalidation();
  test_runtime_stale_view();
  test_runtime_counter_exhaustion();
  std::puts("T15_JOURNAL_OBSERVATION_REFERENCE_PASS cases=19");
}
