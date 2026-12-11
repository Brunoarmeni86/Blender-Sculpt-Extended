# STABLE01 — operational Word Clear candidate (2026-12-11)

Candidate source: 1994ccbed87fa3f80bc3159562f8846c27e32ecc; base: bdf703980f1daa74bf60f75bd2438320e1debae4. Separate experimental branch only. Stable and RC2 convergence branches are unchanged.

The prior TABLE04–06 cumulative audit reports 12 native WORD exercise receipts. It does not certify release-default operation. This candidate selects the existing word route when BLENDER_MULTIRES_XPERF_WORD_CLEAR is unset; explicit 0 or any invalid value selects the legacy loop. Explicit 1 remains supported. All original successful-flush, mutex, dirty-coordinate, layout/extent, partial-word and invalid-footprint boundaries remain unchanged. The source comparison reports one changed C++ file, +4/-1.

No native compilation, CI execution, timing or release authorization yet. The code commit returned no push workflow runs. The 34–45 sample independent reconstruction drift and protected fallback differences remain open. S03 scoped scratch repair evidence is not a general production certificate.

Next use the existing pinned Windows build/runner. The existing stable01-xperf-audit modes explicitly set Word Clear 0 or 1, so they can check regression of both routes but do not independently certify the unset default or trace-off improvement. Run additional matched native default vs explicit-0 strokes with identical fixtures and other settings, checking dirty retention on failure, partial words, Mask/Hide, Undo/Redo, save/reopen, protected geometry and channel independence. Compare full-stroke p50/p95 with tracing off. No promotion on count-only evidence. Keep the existing release contract and persistence-localization gate; do not broaden this experiment to PBVH or sparse storage without their separate gates.
