# PERF06 — Correctness, Performance & Extreme Scalability Consolidation

Decision 2026-12-06: one cumulative development cycle and one intended native Windows build, followed by progressive validation with independent flags. A second build is allowed if correctness requires it. Do not start a build until source audit and preflight gates are satisfied. Keep XPERF independent; no implicit merges. Keep Blender-compatible persistent data and uniform full-resolution Multires independent of VME.

## Prior evidence (conversation report; archive not independently revalidated in this checkpoint)

PERF03_NATIVE_20261206_195250_732.rar, binary 6dfded7145ca85561abc5eaa549513201e125ed7. Reported: 19/19 configurations executed, 192/192 native exit zero, 19/19 configurations not certified. Regional commit median 0.236 ms vs global 31.258 ms; reported median per-configuration speedup 133.6x; cycle 3.115 vs 34.038 ms, reported median speedup 10.9x; L5 cycle up to 32.9x. Regional reopen divergence up to 9.31e-10; global/fallback layer_hash changes despite exact reopened geometry. Canonical repeatability 21/21; Strength reconstruction 6/6 in dedicated cases; 189 CCG alloc/retire events matched in observed logs. Treat these as reported baselines, not fresh measurements or certification. Subdiv 43/43 previously reported. S300 source changes at 43d38c2d992d4500cdb26d7676c362fb8877958b not covered by that binary.

## Work packages

- PERF05-A/B: reconcile retained CCG with canonical persistent master; locate first differing operation, exact FP order, base/delta composition, seam and dirty coverage; no tolerance relaxation or global fallback disguised as regional success.
- PERF05-C: separate logical content, exact payload, sparse allocation and raw storage fingerprints. Keep legacy hash and diagnostics; do not relabel an unclassified discrepancy as PASS.
- PERF05-D/E: Strength reconstruction, change level, Undo/Redo, preserve other layers, masks/hide, shape keys and save/reopen; test old project compatibility. No default activation without evidence.
- S300-I2: audit signed/unsigned counts and byte offsets; no topology format changes.
- S300-M1/M2: report CCG, master, Undo, PBVH, staging, logical GPU payload and physical residency separately; remove dense duplicates only when ownership/lifetime proven.
- S300-P1: verify initial face bounds reuse including parent/orig bounds, seams, mixed materials and finite/nonfinite inputs.
- S300-D2: inspect full render lifecycle before eviction; batches borrow buffers; multi-view/passes, fence lifetime, revisions, fallback and shared IBO ownership must be proven. Defer unsafe implementation, no silent fidelity downgrade.

## Native gates on the same binary

T1 repeat 19 PERF03 configurations; T2 canonical replay and persistence, exact comparisons; T3 legacy file compatibility and Undo/Redo; T4 isolated OFF/ON performance; T5 cumulative flags; T6-T10 S25/S50/S100/S150/S300 (stop on memory pressure, allocation failure, correctness failure or invalid evidence). Baseline OFF, individual ON, cumulative ON; measure same fixture, actual sample count, warm/cold timing, p50/p95/max, dirty nodes/samples and actual route activation. Record CPU stroke/commit/update separately from GPU frame time; no instrumented timings mixed with clean timings. Do not write artist originals. Targets: preserve >100x regional commit median advantage and ~3 ms L5 cycle, zero canonical mismatch, 300M persistent uniform samples as a scale target, not a measured result. User hardware RTX 3080 10 GiB; RAM/headroom must be measured locally. Each commit remains independently reversible.

## Definition of done

Source-level evidence, independent tests, native build provenance, explicit pass/fail/incomplete, no hidden fallbacks, and separate correctness/performance gates. No claim of single-build success until native campaign. 
