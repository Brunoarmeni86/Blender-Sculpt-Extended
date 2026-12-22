# 18D — Ordered preservation register
Read 18A routing (all 162 refs), 18B direct source probes, 18C selected patches, 17H04A/B history, 17H05 native evidence, 17E01 physics V33 evidence. These complement 01–16; no duplicate release certification.
## Evidence grades
D design; S actual source; T test source; B verified build; N native numerical result scoped to fixture; R release qualification. Record integration separately per pinned target. A matching blob proves file equality only; differing blobs need semantic diff; 404 is path absence at inspected ref, not global feature absence.
## Dependency order
1. Identity, ownership, allocator, transaction, Undo, persistence, RNA/DNA and depsgraph. Finish M05 scope and existing release gates before production changes.
2. CCG/subdivision, layer evaluator, normals, PBVH and GPU draw; establish numerical and memory parity.
3. Structural topology (symmetry, Separate, remesh, GuidedQuad), attributes, masks and paint.
4. Sculpt algorithms, anchored projection, physical brushes, deformation; isolate optional routes.
5. Animation, shape keys, Draw Transport, interoperability, UI.
6. Bake, mapping, displacement, Cycles, shared microgeometry; retain donor multipass infrastructure and test exactness.
7. Build, packaging, licenses, CI and independent handover across all preceding lanes.
## Specific recovered implementations
- ANG01A reorders update-tag check before visibility while preserving unconditional counter reset. Patch provenance Angelo 2.5 9fba39a672123dfaf88a2727daa9ff0c36ec8714 GPL-2.0-or-later. Target excerpts below; verify behavior, not comment.
- ANG02 bounded VBO update for loose edge factor, integer range check and legacy fallback; selected target blobs identical to each other, not proof of ANG02 integration. Check helper and other extractors.
- ANG03B mesh and memory telemetry adapters; area estimate, edge incidence, physical and optional commit headroom. Triangulation cache outside explicit scratch budget. No active remesh gating established.
- SCP V04 strictly interior four-neighbor averaging, same accumulation order, opt-in BLENDER_SCP_GRID_INTERIOR_V04; marker absent in both target files. Native compile blocker in historical branch history; no admission.
- XPERF XP02-N3B strict interior bounded tile oracle after stitch, read-only, authority=0. Not permission to retire dense normals. BUILD10 subdiv_ccg.cc 4551 lines vs migration 2258, 23 vs 4 distinct inspected markers; semantic port review required.
- Physics V32/V33 actual Clay/Clay Strips, editor writeback and local solver changes, native test source/CTest registration. BUILD10 contains older V15 header, migration path 404. V33 qualification not established.
- ZBrush deterministic OBJ layer bundle core exists on feature branch; exact path 404 on both target pins. Native adapter pending in historical docs.
- Bake see 17A03: multipass and memory infrastructure donor-only by inspected markers; do not infer parallel map execution.
## ANG01 target excerpts

### build10
```cpp
void calculate_pending_parents_for_node(const DepsgraphEvalState *state, OperationNode *node)
{
  /* Update counters, applies for both visible and invisible IDs. */
  node->num_links_pending = 0;
  node->scheduled = false;
  /* Invisible IDs requires no pending operations. */
  if (!check_operation_node_visible(state, node)) {
    return;
  }
  /* No need to bother with anything if node is not tagged for update. */
  if ((node->flag & DEPSOP_FLAG_NEEDS_UPDATE) == 0) {
    return;
  }
  for (Relation *rel : node->inlinks) {
    if (rel->from->type == NodeType::OPERATION && (rel->flag & RELATION_FLAG_CYCLIC) == 0) {
      OperationNode *from = static_cast<OperationNode *>(rel->from);
      /* TODO(sergey): This is how old layer system was checking for the
       * calculation, but how is it possible that visible object depends
       * on an invisible? This is something what is prohibited after
       * deg_graph_build_flush_layers(). */
      if (!check_operation_node_visible(state, from)) {
        continue;
      }
      /* No need to wait for operation which is up to date. */
      if ((from->flag & DEPSOP_FLAG_NEEDS_UPDATE) == 0) {
        continue;
      }
      ++node->num_links_pending;
    }
  }
}

void calculate_pending_parents_if_needed(DepsgraphEvalState *state)
{
  if (!state->need_update_pending_parents) {
    return;
  }

  for (OperationNode *node : state->graph->operations) {
    calculate_pending_parents_for_node(state, node);
  }

  state->need_update_pending_parents = false;
}

void initialize_execution(DepsgraphEvalState *state, Depsgraph *graph)
{
  /* Clear tags and other things which needs to be clear. */
  if (state->do_stats) {
    for (OperationNo
```

### migration54
```cpp
void calculate_pending_parents_for_node(const DepsgraphEvalState *state, OperationNode *node)
{
  /* Update counters, applies for both visible and invisible IDs. */
  node->num_links_pending = 0;
  node->scheduled = false;
  /* Invisible IDs requires no pending operations. */
  if (!check_operation_node_visible(state, node)) {
    return;
  }
  /* No need to bother with anything if node is not tagged for update. */
  if ((node->flag & DEPSOP_FLAG_NEEDS_UPDATE) == 0) {
    return;
  }
  for (Relation *rel : node->inlinks) {
    if (rel->from->type == NodeType::OPERATION && (rel->flag & RELATION_FLAG_CYCLIC) == 0) {
      OperationNode *from = static_cast<OperationNode *>(rel->from);
      /* TODO(sergey): This is how old layer system was checking for the
       * calculation, but how is it possible that visible object depends
       * on an invisible? This is something what is prohibited after
       * deg_graph_build_flush_layers(). */
      if (!check_operation_node_visible(state, from)) {
        continue;
      }
      /* No need to wait for operation which is up to date. */
      if ((from->flag & DEPSOP_FLAG_NEEDS_UPDATE) == 0) {
        continue;
      }
      ++node->num_links_pending;
    }
  }
}

void calculate_pending_parents_if_needed(DepsgraphEvalState *state)
{
  if (!state->need_update_pending_parents) {
    return;
  }

  for (OperationNode *node : state->graph->operations) {
    calculate_pending_parents_for_node(state, node);
  }

  state->need_update_pending_parents = false;
}

void initialize_execution(DepsgraphEvalState *state, Depsgraph *graph)
{
  /* Clear tags and other things which needs to be clear. */
  if (state->do_stats) {
    for (OperationNo
```

## Next gates
Complete actual branch ancestry/diffs and dependency inventory, retrieve native reports, reconcile exact release flags and tests. No production edits or automatic cherry-picks. Tag enumeration blocked by connector.
