# PP07 CPU Paint consolidation — PP07D / V10

## Verified checkpoints
- V8 PP07B native L6 benchmark and two-stroke Undo/Redo passed on the local Windows build.
- V9 PP07C native L6 benchmark: 6,690,816 samples. Uploaded V9 Undo/Redo archive (build 5d2357ea3453): both OFF/ON reports COMPLETE; each of five phase fingerprints identical, Undo restores first stroke and Redo restores second. ON: 64 parallel factor dabs, 2,768 direct-value grids, 2,037,771 direct pixels. No budget aborts. This is not a general validation of every brush/level.
- PP07D standalone differential tests: Linux GCC, Windows MSVC, ASan, UBSan, TSan passed in run 46240414534, including the four-worker mixed resident/cold grid comparison. Does not compile or exercise Blender integration.

## Implementation
- PP07 / PP07B: compact delta stream, grid-owned deltas, bounded topology cache, parallel factors with strict guards, parallel master staging, tight ROI, sparse Undo and selective PBVH dirty nodes.
- PP07C: adaptive small dabs, initialized custom curve table evaluation, in-place final RGBA staging, SSE2 projection with scalar fallback.
- PP07D: plain dry MIX, same display/master level, density 1, parallel-factor eligible. Preflight unique grid ownership. Each worker calculates node factors and directly consumes resident interior samples; serial stream contains only seam and non-resident factors. Original serial closure and cold-source sampling remain authoritative. No live master writes before all staging and Undo capture succeed. Persistent factor scratch uses eight independent slots; each slot retains <=2 MiB after the dab. Batch budget is separate; this is not a total memory cap.
- Flags: BLENDER_PP07D_FUSED_V01, BLENDER_PP07D_WORKER_SCRATCH_V01. OFF remains the common current binary with PP07C enabled and topology cache disabled. Shared cleanup is not an historical binary comparison.

## Audit changes
- Reject out-of-range signed physical indices and unsafe projection dimensions before arithmetic.
- Verify unique/valid grid ownership for fused path, avoid redundant resident preflight.
- Retained scratch counter only counts previously used slots; overflow-safe byte accounting.
- Validate all live/stored grid payloads and sparse pixel indices before Undo payload exchange. Attribute activation/ensure precedes this preflight; this is not a global metadata transaction.
- Preserve exact floating-point delta arithmetic, seam closure and source immutability.
- Four prior C4100 warnings were corrected in PP07B.
- V10 launcher prints failed logs and compares same-phase HR fingerprints automatically, writing validation.json and retaining ZIP on fingerprint mismatch.
- Extended V10 Undo probe: Undo both strokes including initial cold master, Redo both, require actual fused/resident path use in ON.

## Native gates still open
1. Full Blender Release compilation and run V10 OFF/ON with identical L6 fixture and replay. Review medians, p95, each phase fingerprint, activation and memory. Profile time for fused compute is attributed to collect.
2. Run pp07d_undo_probe.py via V10 launcher. Test full cold/warm Undo/Redo sequence; require exact phase fingerprints. No claim of pass until actual run.
3. Isolate FUSED and SCRATCH if combined change regresses. PP07B/C adaptive thresholds remain empirical.
4. Additional native coverage: custom curve + masks/hidden seams, automasking/texture fallback, wet and non-MIX fallback, lower-level projection, topology changes, memory pressure, multi-object and multiple attribute Undo/Redo. Standalone TSan does not validate Blender native worker dependencies.
5. Native drawing remains PBVH node tagging, not partial GPU buffer writes. Full Factors/Paint/Stage kernel fusion across all brush modes and GPU compute are future work. L7/L8 scalability and higher-resolution fixtures belong to PP08.

Do not remove reference paths or enable new flags globally before the native gates. Preserve PP07C as a bisectable checkpoint.
