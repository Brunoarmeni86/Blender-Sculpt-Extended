# Unified Multires Face Sets — P0 requirement

User-confirmed requirement: Face Sets must behave as one system from Multires L0 through the highest retained level. This supersedes the narrow allocator-only scope of C02 in EXTENDED_AUDIT_COORDINATION.md; coordinate with C03, C04, C05 and C10.

## Invariants
- One logical authoritative Face Set domain and ID namespace, including native base IDs and retained HR regions. Stable ID/color mapping across levels. Audit existing master/bridge before choosing physical storage; no unnecessary rewrite.
- Same tools and semantics for create, paint, initialize, pick, gesture, hide, extract and undo/redo at every supported level. Preserve current working Hide performance.
- Coarse projection is necessarily lossy visually for mixed fine regions, but level switching alone must never destroy retained fine IDs. Define deterministic projection and mixed-region handling. Explicit coarse edits affect only intended footprint; untouched fine detail remains unchanged. Document policy for deliberately overwriting mixed regions and protected/hidden samples.
- All allocation paths use a checked shared namespace independent of experimental safe-write flags. Reject exhaustion before mutation. Optional maximum-ID cache only after complete invalidation/ownership audit.
- Undo/redo must restore exact authoritative data and derived projections across level switches; save/reopen, modifier changes, topology identity and cache invalidation must be covered. No partial publication on refusal.

## Audit and implementation gates
1. Inventory native base, L0 bridge, retained HR master, display projection, ID allocation and all readers/writers. Pin SHA and flags. Determine existing behavior before patches.
2. Test mixed HR islands on one base face, L7->L0->L7 without edits, L0 edits on adjacent and mixed regions, L3 edits, seam/duplicate consistency, hidden protection, gesture front/back policy, ID exhaustion, stable colors, extract, undo/redo across levels and save/reopen.
3. Unify only missing behavior, preserve existing valid paths. Compare L0/L1/L3/L5/L7 on identical fixtures. Reference CI is not native validation; require full native compile and smoke before cumulative manual test.

Status: specification confirmed, implementation and native verification pending. No source changes in this commit.
