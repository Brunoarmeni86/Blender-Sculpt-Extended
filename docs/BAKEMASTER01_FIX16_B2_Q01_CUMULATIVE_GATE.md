# FIX16-B2 — Q01 cumulative qualification gate

Static audit checkpoint, 2026-12-29. Branch: `experiment/bakemaster01-fix16-b2`. No native compilation, tests, benchmark or GitHub Actions executed by this audit.

## Source routes inspected

- `bake_passes_impl`: the fusion-group attempt precedes fusion-pair, followed by ordinary `bake_prepared_pass`; `FusionPairStatus::Failed` terminates the batch, whereas refusal allows another route.
- The ordinary multipass route keeps a reference only for consecutive passes with matching high-reference mode and with `BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01` enabled.
- `prepare_bake_reference` now checks pointer identity (cage, level mesh, evaluator), level/top level, source and level element counts, and coordinate payload size/availability. It rebuilds on mismatch.
- The compact reader is selected after shadow verification and validates raster face/corner sizes; opt-in release requires both compact read and compact release flags.
- Fusion pair/group pixel availability and alias checks precede destructive tile clears; the tiled scalar finish branch has explicit cleanup.

## Unresolved blockers (do not promote)

**Q01-01 — Geometry revisions:** pointer/count checks cannot detect in-place vertex, UV, topology or evaluator edits. Establish an authoritative invalidation/revision contract or constrain reference reuse to a provably immutable invocation scope. Do not add a per-pass O(N) fingerprint without measurements.

**Q01-02 — Native compilation:** MSVC Release/Debug build on the intended Windows runner, including local RAII destructor, mesh/evaluator pointer types, array/Span constructors, and nested fusion/tiled paths.

**Q01-03 — Lifetime:** verify that no borrowed `MeshArrays`, `GridCoordRasterView`, worker, or filtering view survives `reference.clear()`; include prepared, tiled, failure and cancellation paths.

**Q01-04 — Output semantics:** `Failed` blocks fallback but does not restore already-written pixels. Validate cancellation, buffer alias/unavailable, finish failure and sequential group partial commits.

**Q01-05 — Correctness:** pixel-exact parity where required (normal/displacement/vector), mixed batches, UDIM/tiled, L0 and high-reference, sparse/degenerate UVs and invalid compact layouts.

**Q01-06 — Memory/performance:** compare legacy, compact shadow and compact release; report peak process RSS/commit, mesh/reference bytes, raster time and full bake time. The shadow allocation budget is not a process-wide peak-memory bound.

## Proposed one-campaign sequence — requires explicit user approval

1. Build and compile smoke on Windows/MSVC, collect compiler errors before any benchmarks.
2. Run focused correctness/lifetime/failure-injection tests; stop promotion on first correctness failure.
3. Run output parity matrix, including multipass, fusion, UDIM, cancellation and prepared handoff.
4. Only after correctness, run a single A/B/C performance campaign (legacy/shadow/release) with memory peaks and confidence intervals.
5. Publish run IDs, exact commit, flags, logs, artifacts and a PASS/FAIL/UNVERIFIED table. Never infer PASS from successful compilation alone.

## Status

Implementation on experimental branch only. **Q01 is UNVERIFIED.** BUILD10 and main are protected. No automatic test/Action launch.

## Native Q01 execution log — 2026-12-29

- Infrastructure workflow: `Brunoarmeni86/BSE-Build-Infrastructure/.github/workflows/bakemaster01-fix16-b2-q01.yml`, manual `workflow_dispatch` only; runner `BRUNO-BSE-01`.
- Run [52628378318](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52628378318): **FAIL before compilation**. The initial workflow called `.Trim()` on a null `git branch --show-current` result in detached HEAD. Fixed in infrastructure commit `1d3612d34e65b7165863429604515ff341eb9d3f`.
- Run [52630116471](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52630116471): **FAIL in MSVC Release compilation**. Runner, idle, disk, RAM, BUILD10 hash and clean checkout preflights passed. Compiler diagnostics included `C2665` near `multires_bake.cc:3597` (raster overload), `C4430/C2143` near 4742 (subdivision type), `C2061` near 4836 (raster view), and parsing errors near 4909. Checkout restoration, original HEAD and BUILD10 integrity checks passed. Artifact upload also failed because GitHub Actions storage quota was exhausted; workflow logs remain available.
- Source corrections: commits `d855c116aec40362eda7dccbd2ddfe0b5d900093`, `8a1ee6a65c91358131b4ec28722403d640ca16ba`, `012247a35e6ca862d746230f5831ef98bde1ba94`. Qualified `subdiv::Subdiv` and raster view types, corrected preflight parentheses, and routed displacement raster through the generic reader. **These corrections have not yet passed native compilation.**
- Infrastructure commit `bf8b39fdbf962880133a33eca7fe1f1adbd6c3c4` pins source `012247a35e6ca862d746230f5831ef98bde1ba94` and marks artifact upload `continue-on-error`, preventing exhausted storage from obscuring compilation results. This does not resolve artifact storage quota.

### Updated qualification status

| Gate | State | Evidence |
| --- | --- | --- |
| Runner and resource preflight | PASS (run 52630116471) | Action logs |
| BUILD10 unchanged after failure | PASS (run 52630116471) | Action logs |
| MSVC build of prior source `f716af65` | FAIL | Compiler diagnostics in run 52630116471 |
| MSVC build of corrected source `012247a3` | NOT RUN / UNVERIFIED | Awaiting manually dispatched new run |
| Native startup, pixel parity, lifetime, A/B/C performance | NOT RUN / UNVERIFIED | Q01 gates remain open |
| Artifact upload | FAIL (quota) | Action logs |

**Next authorized step:** manually dispatch a **new** FIX16-B2 Q01 workflow run on infrastructure `main` (not rerun an older pinned workflow revision), then inspect compiler diagnostics. No tests or Actions were launched as part of this documentation update. Do not promote FIX16-B2 until all required gates pass.

## B2-C1/C2 incremental checkpoint — 2026-12-30

- Source commit `0db4630173cc961fb24e43909e34a30193f01807` fixed a missing closing parenthesis in the reference-reuse condition after native run [52631517803](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52631517803) reported `C1075` near line 4889 and cascading `C2187` errors. This correction remains **uncompiled**.
- Source commit `39473024a21108fc2b7412e984cb2392ca966aa2` adds conservative cache-reuse guards: high-reference mode requires a retained high-resolution mesh, and a materialized mesh view must have a consistent backing mesh identity. On mismatch, the cache is cleared and rebuilt. **Not compiled/tested.**
- B2-C1 authoritative geometry revision/in-place invalidation remains **OPEN**: these guards cannot detect vertex/UV/connectivity edits preserving pointer and counts. No unsupported claim of geometry correctness or speedup.
- B2-C2 borrowed-view lifetime, cancellation, and worker synchronization remain **OPEN** until native verification. Do not equate guard presence with complete ownership proof.
- Infrastructure workflow `bakemaster01-fix16-b2-q01.yml` is currently pinned to `0db4630173cc961fb24e43909e34a30193f01807` to isolate the syntax correction; the newer `39473024` source change is deliberately **not included** in that compilation gate. Do not start an Action automatically. Keep BUILD10 and main unchanged.

## B2-C2 failure-lifetime checkpoint — 2026-12-30

- Source commit `c1d78c90b3f74d19e81d569a4652cc80d0d4611a`: in `raster_prepared_pass`, a failed staged raster clears the reference after the raster scope unwinds; a failed raster or `finish_images` also clears the reference even if `keep_reference` was requested. This prevents a failed pass from retaining a ready cache for a subsequent pass. It does **not** make already-written pixels atomic or provide rollback.
- The reference is still borrowed by synchronous raster views only; asynchronous handoff, in-place geometry revisions and cancellation races remain open gates. Native compile/parity/lifetime verification **NOT RUN** for this commit.
- Preserve the manually dispatched compile workflow pinned to earlier syntax-only commit `0db46301`; qualify later source commits separately after the syntax baseline compiles. No Actions launched.

## B2-C2 early-exit cleanup — 2026-12-30

- Source `e1d352567db27a1ea7f97e951f40a240e3ee8864`: `bake_prepared_pass` clears `BakeReferenceCache` on entry guard failure/cancellation, `prepare_bake_reference` failure, and invalid sampled-surface data, before any raster-local borrower is constructed. Complements the prior raster/finish failure invalidation in `c1d78c90`.
- Status: **implemented on experimental branch, not compiled or native-tested**. Does not provide output rollback, asynchronous lifetime guarantees or revision-based invalidation. Q01 remains blocked; isolated compile workflow still pins `0db46301`. No test or Action was started.

## B2-C2 post-pass cancellation checkpoint — 2026-12-30

- Source `f165decd44589e6a7a5caef0db364fdb6a14d20f` clears the batch-local reference on `multiresbake_test_break(passes[i])` after a successful ordinary prepared pass and before returning from `bake_passes_impl`. This closes the explicit post-pass cancellation exit when a reference was retained for the next pass.
- Status: source published, **not compiled/tested**. No output rollback; already completed image writes may remain. Fusion failure/cancellation, in-place geometry revision and borrowed-view lifetime still require independent native verification. The Q01 compile workflow stays pinned to `0db46301` for isolation. No Action launched.

## B2-C1 strict reference ownership gate — 2026-12-30

- Source `6eb9fae7924c64247f0d53407198e5e1e84eb0e8` adds opt-in `BLENDER_MULTIRES_BAKE_STRICT_REFERENCE_OWNER_FIX16`: ordinary multipass reference reuse is permitted only if both `owned_cage` and `owned_level_mesh` are private to the synchronous batch. Without the flag the existing reuse path is unchanged for comparison. This can reduce reuse frequency and is **not** a performance optimization by itself.
- Scope limitation: this gate applies to ordinary multipass reuse; it does not yet constrain fusion group/pair or prove in-place immutability of privately owned geometry. No authoritative revision counter, per-pass O(N) fingerprint, or asynchronous ownership guarantee is claimed.
- **Not compiled/tested.** Existing isolated compile workflow still pins `0db46301`; update its pin only in a distinct qualification step after syntax baseline passes. No Action launched, BUILD10/main untouched.

## B2-C1 fusion dispatch ownership gate — 2026-12-30

- Source `1c13d01f05f7bee44005420d1eb3d1c2c08e6443`: the opt-in strict reference owner flag now gates fusion-group and fusion-pair dispatch in `bake_passes_impl`, in addition to ordinary multipass reference reuse. When `owned_cage` and `owned_level_mesh` are not both present, strict mode falls back to sequential baking rather than entering fusion. Default behavior is unchanged.
- Important limitation: private batch ownership does not by itself prove in-place immutability or worker lifetime correctness. It may suppress fusion and affect performance; measure fallback rates and output parity before promotion.
- Implementation published only; **no native compile, tests, benchmark or Action launched**. Existing Q01 compile workflow stays pinned to earlier syntax baseline `0db46301`; BUILD10/main untouched.

## Q01 cumulative compile candidate — 2026-12-30

Run [52632547224](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52632547224) on `0db46301` failed MSVC compilation (first C2059 at line 4916, cascading errors, C1003). Checkout restoration and BUILD10 integrity passed; artifact quota remains exhausted.

Source `1804a5569a7452071bf99267376bf6189ec8bd58` replaces the nested invalidation predicate with independent identity, missing high mesh, materialized view and grid-coordinate checks. Compact counts must match the actual raster mesh; view backing identity is checked against that mesh. This is a conservative semantic tightening, not merely formatting. Infrastructure `98bb1b47ca55310bc19aee140c103c4f09fd5226` pins this cumulative candidate, including intervening B2-C1/C2 changes, superseding the isolated syntax pin. Native compile and correctness remain unverified. No Action launched.

## Q01 native compile gate PASS — 2026-12-30

- Run [52637721149](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52637721149), job `162891499029`: SUCCESS. Exact candidate `1804a5569a7452071bf99267376bf6189ec8bd58`, infrastructure `98bb1b47ca55310bc19aee140c103c4f09fd5226`.
- Verified log evidence: runner, idle machine, disk >=60 GiB, free RAM >=12 GiB, protected BUILD10, clean checkout, exact candidate identity, MSVC Release compile, isolated install, executable existence, startup and embedded source hash `1804a5569a74`, checkout restoration, exact original HEAD and unchanged BUILD10 all PASS. Compile approximately 2m48s; run approximately 3m42s.
- Artifact upload actually failed because storage quota is exhausted; the non-blocking upload step and overall job reported success. Logs remain accessible. Do not treat artifact upload as verified.
- Status: cumulative B2-C1/C2 candidate **compiled and startup-verified**, not functionally or performance qualified. Previous syntax failures superseded for this candidate only. No pixel parity, compact/fallback coverage, in-place revision proof, cancellation/output rollback, RAM or performance results yet.
- Next: finish compact reference safety/lifetime audit; FIX16-C1 UV overlap optimization; FIX16-C2 redundant geometric processing; FIX16-D1 cumulative native qualification with exact candidate identity, output parity, fallback coverage, RAM and timing comparisons. Keep strict ownership opt-in pending evidence. Preserve BUILD10 and no merge to source main. No new test, benchmark or Action launched.

## FIX16-C1-A exclusive-band UV overlap early rejection

Source `5ea706079090e842208c61f69ae4d623e73534a3` adds opt-in `BLENDER_MULTIRES_BAKE_UV_OWNER_REJECT_FIX16` in `set_rast_triangle`. Exclusive row-band owners reject a candidate before barycentric evaluation if its best possible key (center inside, raster index) cannot beat the published owner. Existing compact/wide comparator is reused; shared locked regions and flag-off behavior unchanged. No additional allocation. Expected benefit depends on overlap density and flag-check overhead; parity and timing unverified. Test compact/wide owner keys, inside/outside ties, equal index, empty owners, seams, fusion and exclusive/shared bands. Source published, not compiled or tested. Q01 workflow remains pinned to compiled checkpoint `1804a556`. No Action launched.

## FIX16-C1-B prepared center reuse

Source `3941b1d860eecc4e6b5734b9c82ca1d5caeb1159` makes the single-sample `flush_pixel` path consume its existing optional `prepared_center` rather than unconditionally recomputing center barycentrics. `BLENDER_MULTIRES_BAKE_UV_CENTER_REUSE_FIX16` enables forwarding from the owner-selection path, alongside existing CENTER_REUSE_FIX04. Existing FIX04 flag users also gain the single-sample change. No new buffers. Verify exact pixel parity for single sample, supersampling, fusion, seams and degenerate UVs, and measure flag overhead and actual owner-path coverage. Source published, not compiled/tested; Q01 pin unchanged. No Action launched.

## FIX16-C1-C scalar supersampling prepared UV

Source `9312631f300ee9bc66204c1274a3b716c3d3b677` adds opt-in `BLENDER_MULTIRES_BAKE_SCALAR_TRIANGLE_UV_FIX16`. For non-fused quality pixel traversal (side > 1), prepare existing FusionPreparedUVFix04 coefficients once per triangle and reuse in scalar subpixel evaluation. Existing native fallback for degenerate/nonfinite determinants retained; center and fusion paths unchanged. No new heap buffers. Exact parity against active native UV solver modes, coverage masks, seams and timing must be established before promotion. Source published, not compiled/tested. Q01 pin remains `1804a556`; no Action launched.

## FIX16-C1-D scalar UV axes reuse

Source `cb677c18215db1f0a7e2006e75a42176aff7c004` adds opt-in `BLENDER_MULTIRES_BAKE_SCALAR_UV_AXES_FIX16` to scalar supersampling for side 2–4. Two fixed four-float stack arrays reuse normalized sample coordinates along each axis; 2*S*S coordinate divisions become 2*S at source level, with original sample traversal retained. Larger sides and flag-off use direct expressions; fusion and single-sample paths unchanged. Compiler optimization may already remove redundant operations; exact rounding parity and measured benefit remain unverified. No heap allocation, compile, test or Action. Q01 pin remains compiled checkpoint `1804a556`.

## FIX16-C2-A deferred scalar vector geometry

Source `c2a3108e3d54e316575e70a8acc38b45e9961505` adds opt-in `BLENDER_MULTIRES_BAKE_SCALAR_CENTER_ONLY_FIX16` in scalar supersampling. For side 2–4 and bakers declaring quality_full_center_only(), retain accepted barycentrics in a fixed 16-entry stack array; full coverage skips the unused subpixel geometric sum and existing finalizer samples exact center. Partial coverage replays accepted samples in original order; empty coverage retains existing fallback. Current vector baker declares this capability and its sample has no result side effects. Other bakers/fusion unchanged. Theoretical full-coverage geometry sample count S*S+1 -> 1, not measured speedup. Verify exact output parity, partial/empty coverage, tangent/object space, diagnostic sum differences, stack overhead and runtime. Source published, not compiled/tested. Q01 pin unchanged; no Action launched.

## FIX16-C2-B typed fusion normal reuse

Source `1c655deeaade9a991e11c0f118ba25ef9fa418eb` adds opt-in `BLENDER_MULTIRES_BAKE_NORMAL_SAMPLE_REUSE_FIX16`. Normal baker advertises sampled-surface identity via separate virtual key; existing per-pixel sum cache compares identity and normal/displacement domain. Normal sample accumulation has no result side effects; per-consumer finalization retained. No heap allocation. Benefit requires multiple compatible normal consumers in the same fusion packet; admission/real workload frequency not yet established. Verify mixed normal/vector keys, repeated normals, distinct surfaces, flag-off parity and timing. Not compiled/tested; Q01 pin unchanged. No Action launched.

## FIX16-C2-C1 prepared CCG cell integration

Source `f76772b8ca41e0d70a5d0616423efeff18861430` introduces value-only BakeGridCellFix16; `73e2d6acbcbe932c40c03203f990a657f842bf5f` moves the existing flag forward declaration before Grid and wires opt-in `BLENDER_MULTIRES_BAKE_GRID_CELL_FIX16` into Grid::sample. Same bilinear helper, index rules and arithmetic; legacy path remains. Descriptor is currently prepared per sample, not shared across consumers. No demonstrated savings; per-sample flag lookup may regress performance. Verify declaration scope, compilation, exact parity including grid boundaries, and timing before promotion. Next: explicit packet-local descriptor reuse with matching grid size and surface lifetime. Q01 pin unchanged; no tests or Actions launched.

## FIX16-C2-C2 packet-local grid cell reuse

Source `e4ecc874c1422e0079f071ec1c0261ab711cf155`: opt-in `BLENDER_MULTIRES_BAKE_SHARED_GRID_CELL_FIX16` enables lazy packet-local descriptors for up to 16 accepted samples and multiple consumers. Vector displacement and normals advertise grid side and consume prepared cells; incompatible sizes and unsupported bakers retain original sample path. No geometry pointers in descriptors; no heap allocation; approximately 640 bytes stack on x64. Center-only vector path remains unchanged. Weights still calculated by original bilinear helper. Potential extra virtual dispatch and eager preparation of packet cells on first miss; benefit not established. Verify compile, exact parity, mixed consumers, fallback, boundaries, actual admission and performance. Q01 pin unchanged; no Actions launched.

## FIX16-C2-C3 shared bilinear weights

Source `c62f4ea849a51f6dee7f550bcfc5122e5d1aff9a` stores four float bilinear weights rather than local u/v in BakeGridCellFix16. Same source-level formulas and left-associated weighted sum; compiler contraction/rounding parity remains unverified. Applies to both existing opt-in GRID_CELL and SHARED_GRID_CELL paths. Descriptor grows from 40 to 48 bytes on typical x64, packet array from 640 to 768 bytes. No heap. Two compatible consumers can halve cell/weight preparations, not total bake time. No compile, benchmark or Action; Q01 pin unchanged.

## FIX16-C2-C4 packet validation and dispatch reduction

Source `0625115cb4989f8ab179e18bd22554b41115a79a` hoists quality_grid_side query per consumer and validates finite normalized UVs and supported grid side 2..4097 before sharing prepared cells. Invalid packet marks prepared_side=-1 and falls back to original sampler; this does not repair malformed input in legacy sampler. Standalone GRID_CELL flag path unchanged. No heap, no persistent geometry pointers. Validate boundary parity, malformed input handling separately, flag combinations, compilation and real performance. Q01 pin unchanged; no tests or Actions launched.

## FIX16-C2-D coincident grid loads

Source `c862534601b68a6d3733d1d7f0f285b852acd7d3` reuses coincident corner values in the prepared descriptor; weighted expression unchanged. Interior samples add index comparisons, so benefit is not established.

## FIX16-C2-E tangent frame audit

Do not share inverse matrices across normal and vector consumers by default: normal Cycles TBN uses its own reconstruction, vector Cycles TBN normalizes N/B but not T, and HQ orthonormalizes T. Vector output also packs T,N,B. Existing HQ finalizers already transform once per output pixel. Identical HQ fallback matrices could theoretically be reused, but no demonstrated workload benefit; defer production changes pending actual consumer/admission profiling. Preserve mirrored islands, degeneracy fallbacks and channel packing. No compilation or Actions. Next C2-F cumulative audit.

## FIX16-C2-F1 shared-cell admission audit

Source `b0f919c04ab088628dccc3346883a8553b38fa33` requires at least two active consumers advertising the same supported grid side before preparing shared subpixel cells. Full-center-only consumers are excluded from admission. The first matching side is selected; other sides fall back. This is conservative but does not account for sample-sum cache hits, so actual reuse is not guaranteed. Admission adds virtual queries; profile separately. No compile or Actions; Q01 pin unchanged.

## FIX16-C2-F2/F3 admission and flag overhead

F2 source `46d2eef3848f4a01c75652da38fdae93c704eb29` excludes duplicate typed sample-cache keys from shared-cell admission. This is an admission heuristic, not a proof of actual cache hits. F3 source `109055f32994ac5f361e1e23792d8dd0506a2263` hoists normal reuse and pixel trace flag queries once per fusion pixel. Queries are now unconditional per pixel, so workloads previously skipping them may incur extra overhead; profile before promotion. Consumer capability queries remain for F4 audit. No arithmetic change, compilation, tests or Actions. Q01 pin unchanged.

## FIX16-C2-F4 and D1-A compile gate

Source `a67b171f0010bf761fc5b1ed3a23ffafede0a8ce` validates sampled surface sizes before advertising shared grid compatibility. This does not independently prove per-grid index validity or borrowed storage lifetime. D1-A pins this exact source for isolated native compile/startup using Q01 workflow, preserving BUILD10 and restoring checkout. Compile success is prerequisite, not functional qualification. Subsequent D1-B/C must compare baseline and individual/cumulative flags on identical fixtures, coverage, seams, mirrored UVs, partial/full samples, fallback, cancellation, peak RAM and wall time. No automatic dispatch.
