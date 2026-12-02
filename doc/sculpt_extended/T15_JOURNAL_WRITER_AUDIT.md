# T15.3B — Journal producer audit (initial source census)
2026-12-02. Inspected branch experiment/polypaint-compute-performance-v01 after 403ece8f2574c88067dba59f3c5d8af758542d6c. Source line numbers indicative. No native mutation changes.

## Verified paths
| Source/symbol | Evidence | Classification |
| --- | --- | --- |
| sculpt.cc:10849 apply_translations(Span<float3>, Span<int>, SubdivCCG&) | Adds nonzero translations; local runs and grids merged under CCG journal mutex, cumulative until clear; nonzero delta does not prove a bit change | participating writer, conservative extras possible |
| sculpt.cc:1472 grids branch of original position restore | Copies orig_data.positions to visible slots, tags PBVH nodes; no exact journal registration in this branch | direct restore, incomplete journal risk |
| sculpt_undo.cc:980 restore_position_grids | Waits for compression, decompresses indices/positions, swaps entire grids, records modified_grids and recompresses; no journal update here | direct swap, useful exact grid source, sample extent conservative |
| sculpt_undo.cc:2820 position restore caller | Marks PBVH nodes from modified_grids, marks coords except persistent_position_swap branch (already synced) | distinguish persistent publication from view-only swap |
| sculpt.cc:5975 sculpt_fix_noise_tear; 8338 call | Noise mask texture triggers multires_stitch_grids | post-brush writer outside translation journal |
| multires.cc:3807 multires_stitch_grids | Calls BKE_subdiv_ccg_average_stitch_faces over all faces | global seam route |
| subdiv_ccg.cc:1411 element_accumulator_copy | Directly writes positions, normals and masks; no exact position journal registration here | multi-domain potential, do not infer mask publication intent from write alone |
| subdiv_ccg.cc:1597 BKE_subdiv_ccg_average_stitch_faces | Inner face grids then affected coarse edges and verts | coverage includes duplicate slots on adjacent faces |
| subdiv_ccg.cc:2340 shape_key_ccg_stitch_update_normals | Direct stitch/normal update helper reused for layer weights | derived evaluation path, not necessarily persistent edit |
| multires.cc:729 multires_sculpt_changes_sync | Exact set accepted if nonempty and subset of PBVH candidate; no per-writer participation proof in tested condition | containment != completeness |
| multires.cc:895 multires_sculpt_changes_clear | Clears recorded grid/sample bits and PBVH changes after publication; retains revisions | boundary for journal lifetime, not proof of clean data |

These paths show structural risk; no native lost-write reproduction has yet been obtained. Code search is default-branch-only, so this is not an exhaustive branch census. Remaining writers: all brush-specific direct writes, transform/cloth/pose/physics, undo variants, evaluation/view lifecycle, scripts, topology and mask stitching semantics. Inspect call sites before implementing policy.

## Proposed classification and conservative fallback
Record owner/view/publication epoch plus coverage state for the whole interval: EMPTY, TRACKED, UNKNOWN, INVALID. A known nonparticipating persistent writer must taint the interval; later participating dabs cannot erase taint. Clear only when corresponding publication is proven successful. View rebuild/identity replacement invalidates observations rather than treating as ordinary edits. Derived-only updates require explicit route evidence. Reuse existing PBVH and SculptChangeSet, not a second authoritative storage system.
For first native experiment use full writer whenever scope invalid, unsupported operation, unknown coverage, or no independently verified footprint. PBVH fallback alone is not proof of complete coverage when stitch can write outside tagged nodes. Do not silently change existing layer local commit behavior in this audit.

## Offline reference
tests/t15_journal_coverage_reference.py compares independent raw little-endian float32 position triples across matching scope and epoch; checks missing grids, samples, PBVH coverage and conservative extra journal entries; signed zero and nonfinite handling; 14 synthetic tests. It never authorizes publication. The default 384 MiB combined payload budget deliberately rejects two full L7 snapshots (~594 MiB); native oracle should use a bounded baseline plus streaming live comparison, not this Python reference for full dense production. This reference detects net differences only, not transient writes that cancel out; independent snapshot provenance/topology stability must be established separately. Real native data and runtime costs remain unverified.

## Next
Native read-only scope/coverage observation and bounded streaming comparison; verify layer-local risk separately. No replacement execution route for blocked T13, no native compile, no published regional writer.

## T15.3C — Native-independent observation contract
BKE_multires_journal_observation.hh (19f06c24df33c) defines an allocation-free C++ state model: Empty, Tracked, Unknown, Invalid. Scope contains existing owner/view generation identities, a proposed publication epoch, level and grid layout. The model starts Invalid; attaching to an existing scope is Unknown, not a clean baseline. A tracked writer cannot remove Unknown or Invalid. Partial/failed and attribute-only boundaries cannot clear coordinate coverage. Same-view full position publication requires explicitly supplied successful boundary evidence, matching scope/layout and exactly the next epoch; a separately verified clean binding can re-establish scope. Overflow and stale same-scope rebind are rejected. DerivedOnly requires external proof of no persistent edit and no coordinate-frame/index change. State is observational, not publication authority.
Standalone C++ regression test (ba75f40992d4) has 15 cases; hosted reference workflow (e9e950ef09be3) compiles with C++17 -Wall -Wextra -Werror and runs it separately from 60 existing Python test methods. No Blender writer includes this header yet; epoch source, synchronization, actual owner/view binding, exhaustive writer instrumentation and full-publication proof remain integration work. The model cannot infer trusted evidence or establish completeness by itself. No native build or verified hosted execution yet. Next use read-only native telemetry with the existing CCG mutex/owner registry, then independently compare live position slots over the whole epoch. Never treat a generic journal clear as successful full coordinate publication.
