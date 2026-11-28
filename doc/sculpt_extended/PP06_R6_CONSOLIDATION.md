# PP06 R6c — validated reference checkpoint

Date: 2026-11-28

- Branch: `experiment/polypaint-compute-performance-v01`
- Kernel checkpoint: `ad62476743494735196dc416f1658f3259874996`
- Validated test/CI checkpoint: `ee335f2eb507fb022b5bb6d2c34fd1e2dd25f8ae`
- [CI run 46171709086](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46171709086)

## Verified
All five jobs completed successfully: Linux GCC, Windows MSVC, ASan, UBSan, TSan. The completed logs contain PP06_REFERENCE_PASS; both ordinary reference jobs also contain PP01_REFERENCE_PASS. No sanitizer errors were reported in these runs.

Reference coverage includes the 32 combinations of PP06 flags, changed-only source output, nonfinite factors and colors, budget boundaries, transitive seams, hidden member protection, alpha preservation, missing duplicate influence, and concurrent scratch use (four threads, eight repetitions, 4096 active samples each).

## Consolidated implementation
Changed-only source, last-page cache, direct emission, bounded retained global color scratch, numeric guards, compact group metadata, pooled seam members, singleton fast path, early seam budget checks and initial pool reserve.

R6 changes the representation even with the dense graph flag off; that flag controls singleton fast path and temporary member buffer reuse. The all-off configuration is therefore not a pre-R6 binary baseline. Preserve this distinction in benchmarks.

## Acceptance gates still open
- Independent differential test against pre-R6 kernel (before commit c0210e6984aca512a73386258db7f46bbf955524).
- Actual sizeof(Group) on each compiler; 40 bytes on x64 is a layout estimate, not a measurement.
- Native Blender compile and runtime integration, high-resolution Multires, seams, alpha, undo/redo and repeated stroke equivalence.
- Native V6 latency, peak memory, allocation measurements; compare against the pre-R6 build as well as toggles in the new build.
- Sparse owner page stress and fallback coverage.
- Sanitizers cover the standalone reference kernel only, not the complete Blender runtime.

## Next stages
R3b: opt-in delta stream, preserving before/after values and deterministic publication semantics. R7: adaptive owner storage. Validate separately before V6; PP07 persistent topology follows the benchmark. No claim of measured speedup or release readiness at this checkpoint.
