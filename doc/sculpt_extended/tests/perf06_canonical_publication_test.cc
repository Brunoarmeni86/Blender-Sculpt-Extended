/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_canonical_publication_perf06.hh"
#include <cassert>
using namespace blender::bke::multires_canonical_publication;
int main()
{
  const Scope scope{1, 2, 3};
  const PreparedEvidence exact{true, true, true, true, true, true};
  {
    Boundary b;
    assert(b.refuse_master_without_stores());
    assert(b.next() == Next::RetryMasterAllowed);
    assert(!b.master_committed(scope));
  }
  {
    Boundary b;
    assert(b.master_committed(scope));
    assert(!b.refuse_master_without_stores());
    assert(b.prepare_view(scope, exact));
    assert(b.begin_view_stores(scope));
    assert(b.finish_view(scope, true));
    assert(b.phase() == Phase::Complete);
    assert(!b.begin_view_stores(scope));
    assert(b.next() == Next::None);
  }
  for (int missing = 0; missing < 6; ++missing) {
    auto evidence = exact;
    bool *fields[] = {&evidence.numeric, &evidence.protection, &evidence.derived_queues,
                      &evidence.lifetime, &evidence.exclusive, &evidence.destinations};
    *fields[missing] = false;
    Boundary b;
    assert(b.master_committed(scope));
    assert(!b.prepare_view(scope, evidence));
    assert(b.next() == Next::RebuildOnlyFromCommittedMaster);
    assert(!b.refuse_master_without_stores());
    assert(!b.begin_view_stores(scope));
    assert(b.acknowledge_rebuilt_view(1, 3, true));
    assert(b.phase() == Phase::Complete);
  }
  {
    Boundary b;
    assert(!b.master_committed({}));
    assert(b.next() == Next::Quarantine);
    assert(!b.refuse_master_without_stores());
  }
  {
    Boundary b;
    assert(b.master_committed(scope));
    assert(b.prepare_view(scope, exact));
    assert(!b.begin_view_stores({1, 4, 3}));
    assert(b.next() == Next::Quarantine);
    assert(!b.refuse_view_without_stores(scope));
  }
  {
    Boundary b;
    assert(b.master_committed(scope));
    assert(b.prepare_view(scope, exact));
    assert(b.begin_view_stores(scope));
    assert(!b.refuse_view_without_stores(scope));
    assert(!b.finish_view(scope, false));
    assert(b.next() == Next::Quarantine);
    assert(!b.acknowledge_rebuilt_view(1, 3, true));
  }
  {
    Boundary b;
    assert(b.master_committed(scope));
    assert(b.refuse_view_without_stores(scope));
    assert(!b.acknowledge_rebuilt_view(1, 4, true));
    assert(b.next() == Next::Quarantine);
  }
  {
    Boundary b;
    assert(b.master_committed(scope));
    assert(!b.prepare_view({1, 2, 4}, exact));
    assert(b.next() == Next::Quarantine);
  }
}
