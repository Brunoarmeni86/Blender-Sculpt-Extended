# PERF06 F16 — final source screening and freeze gate (2026-12-07)

Base 6e2134a65034156f3c868472366fa8f14f03da73; CI 47840105432 PASS.
No new performance architecture. This checkpoint is intended to freeze
the cumulative source for one Windows native build after CI succeeds.

## Corrections
- Multires displacement attach, prepared native publication and native shadow
  previously repeated raw allocation + mapping initialization. Use one
  detached construction helper with two MEM_delete-backed unique owners;
  release only after mapping, sampled layer list and callbacks are ready.
  The prepared native publication candidate also remains owned during its
  final compatibility check. Preserve initial detach semantics of ordinary
  attach, original texture matrix (identity for native shadow), and all
  existing binding admission rules. No live reuse activated.
- RNA weight/visibility preparation catches std::bad_alloc before sample
  evaluation and restores previous binding; the caller retains its existing
  scalar rollback/global refresh policy. Do not catch exceptions from
  evaluation as if they were pre-write refusals. This is not a general OOM
  or whole-operation recovery guarantee, including fatal allocator errors.
- S04 regional scratch capacity is capped by the largest selected span in
  addition to nominal tile size, avoiding over-allocation on small regions.
  Keep same range mapping and FP math. Initialize chunk coordinates only
  in their applicable branch; scratch ledger reports actual nominal capacity.
  Region and full S04 keep current derivative policy defaults.

## Open boundaries not silently resolved
- Complete PBVH partition writer census, borrowed evaluator lifetime,
  and exact canonical publication are unproved; keep existing full-scan
  oracle and live canonical publication disabled.
- F15 regional tiling and derivative repair remain opt-in. Degenerate
  tangent count zero is not proof; route and numeric comparisons mandatory.
- Native allocator and evaluator failure after first sample publication,
  cross-channel old-file behavior, GPU node limits/residency, and S300
  throughput require separate native evidence. No DNA changes here.
- Native MSVC not executed. Source-contract and standalone CI do not
  certify actual Blender.

## Reuse the existing Windows launcher
Only after the latest CI is green and local source/build is quiescent.
Preserve existing installed executable; never clean user work or force reset.
Use current checkout with no local changes, fetch audit/t1539-recovery-screening,
fast-forward only, and verify exact expected HEAD. Run
doc/sculpt_extended/tests/run_perf03_windows_matrix.ps1 -BuildOnly.
Record printed executable and embedded binary commit SHA. Same binary:
-ConservativeOnly -ExistingExe ... -BinaryCommit ...
-SubdivOnly -ExistingExe ... -BinaryCommit ...
-Perf06FocusedOnly -ExistingExe ... -BinaryCommit ...
-LayerRetryOnly -CanonicalReplay -Perf06Oracle -ExistingExe ... -BinaryCommit ...
Stop for failures, missing evidence or fallback; do not rebuild between cells.
F15 independent pilot controls use existing runner (see F15 document).
Legacy files on disposable copies, protected channels and progressive S300
remain separate acceptance gates. No measured native improvement claimed.
