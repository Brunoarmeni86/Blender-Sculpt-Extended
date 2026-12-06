# Codex instructions — Sculpt Extended experimental pre-5.4 fixes

You are working on **an experimental development branch**, not on the stable release.

**CANONICAL MASTER ROADMAP (8 Nov 2026):** [All priorities, prototypes, feature backlog, performance gates and Blender 5.4 migration](doc/sculpt_extended/MASTER_ROADMAP_CODEX_20261108.md). Start here; the individual audits remain technical appendices.

**Read this first:** [Pre-5.4 handoff: remesh, gizmo-driven Symmetrize, symmetry/gizmo](doc/sculpt_extended/PRE54_SYMMETRY_REMESH_FIXES_V01_20261108.md).

**Additional priority audit (8 Nov 2026):** [Undo/Polypaint, Multires data integrity, Strength, cache, Pose and test plan](doc/sculpt_extended/PRE54_ADDITIONAL_WEAK_POINTS_AUDIT_20261108.md). Read this alongside the first handoff. Distinguish old fixed bugs from current verified issues.

## Mandatory Multires performance mandate (6 December 2026)

For every task affecting Multires, Sculpt Layers, Sculpt Mode, Undo, Polypaint, Mask, Face Sets, Visibility, PBVH/CCG, or sculpt GPU updates, **read these documents before planning or modifying code**:

- [Active performance-first roadmap](doc/sculpt_extended/PERFORMANCE_ROADMAP_20261206.md)
- [PERF01/PERF02 source deep dive](doc/sculpt_extended/PERF01_PERF02_SOURCE_DEEP_DIVE_20261206.md)
- [Regional transaction and coverage design](doc/sculpt_extended/PERF02_TRANSACTION_AND_COVERAGE_DESIGN_20261206.md)

**Permanent objective:** make ordinary high-resolution sculpt operations cost proportional to the affected region rather than the total dense mesh. Achieve practical responsiveness on tens of millions of samples, reduce memory/copy traffic, and preserve non-destructive layers (including Preserve Other Layers), all independent persistent channels, Undo/Redo, coarse/fine detail, previous projects and Blender interoperability. The original owner and persistent masters are authoritative; CCG/PBVH/GPU are derived views.

This mandate governs the Multires workstream's execution order, superseding the earlier A10.21-first order, not the general feature roadmap or existing correctness obligations. Current priorities are PERF01 (native operational baseline) and PERF02 (recover existing regional writer: no-fail publication, enforce writer coverage, guarded admission), followed by PERF03–07. Shape Keys remain secondary to ordinary sculpt responsiveness. Consult current evidence, not just the most recent audit number.

For every increment:
- State which PERF block and artist-facing bottleneck it addresses; inspect the actual native path and reuse existing implementation before adding infrastructure.
- Distinguish source implementation, diagnostic-only candidate, native route exercise, correctness validation and measured performance. Never promote shadow coverage or an observed notification to native authority.
- Avoid new O(total HR samples) work in a regional operation, per-dab whole-surface scans/copies, repeated metadata discovery and unnecessary view rebuilds; justify and measure unavoidable global fallbacks. Do not trade safety for speed.
- Stage all fallible work before publication; preserve unrelated bytes/domains and validate seam closure. Unknown writers revoke local eligibility before mutation. No global fallback after an unverified partial publication. No blanket activation of legacy-control.
- Measure real strokes, explicit publication, next action, Undo/Redo, cold/warm timing, median/p95, peak RAM, actual copy bytes and rebuilds. Compare equivalent fixtures and previous working build; use standard Blender where applicable. Keep diagnostic oracle runs distinct from minimally instrumented timings.
- Update the performance roadmap or its linked checkpoint with findings, remaining blockers, exact commits, actual test scope and next action. Keep historical audit evidence intact; do not allow audit expansion to substitute for an operational improvement.
- Keep the usable Windows installation and original project files intact. Use VS2022 incremental native checkpoints and lightweight source/standalone CI; no full Linux build unless explicitly requested. Preserve stable release/main. New features and 5.4 porting must not displace current stabilization/performance priorities.

## Intent and constraints
- **Windows toolchain:** always configure and compile this project with Visual Studio 2022 / MSVC v143. Do not use Visual Studio 2026; CUDA 12.8 rejects its host compiler. Keep subsequent builds incremental from the VS2022 build directory.
- The user wants **proposals, candidate rewrites and well-documented experiments available on GitHub** so that Codex can resume work later. **There is no requirement to solve all issues immediately.**
- The branch originates from **tag `v5.2.3-sculpt-extended-20261104`** and deliberately differs from divergent `main`. Keep stable release and `main` unchanged unless explicitly instructed.
- All initial Python patches in this branch are **WIP, untested in Blender**. Do not describe them as fixed or validated. Prefer revising a flawed prototype over building more unverified code on top.
- Preserve **Sculpt Layers, Multires, Polypaint HR, Face Sets HR, Undo, Adaptive Stroke, PBVH optimization and memory optimizations**. No new full-mesh/CCG work in per-dab hot paths.
- The user's chosen sequence is **test and stabilize current 5.2.3 first, then selectively port validated changes to 5.4**.
- Do not merge into `main` or distribute Windows/Linux binaries without testing and explicit approval.

## Tracked work
- **#12 P0** — additive Strength or extra symmetry passes when disabling combined local + reference symmetry.
- **#13 P1** — G/R/S reference gizmo, mode UI, precise surface snap and reliable anchoring/rebinding.
- **#14 P1** — mask-adaptive protected remeshing: mask=1 exactly frozen, mask=0 full remesh, partial mask controls density/influence and safe transition.
- **#15 P0/P1** — gizmo-defined Symmetrize: improve topology-copy correspondence and masked topology stitching; distinguish shape transfer from connectivity reconstruction.

## First-pass actions
1. Read the handoff memo and inspect the complete diff against the release tag; locate source-level assumptions and existing WIP code.
2. Run Python syntax checks, then the headless Blender regression script **if a suitable Blender build is available**. Never claim runtime test without actually running it.
3. Add meaningful fixtures: posed equal topology, unequal topology with protected islands, gizmo off-origin/rotated frame, all mask fractions, multiple contours, UV/Face Sets, Undo/Redo, non-manifold guard, dense meshes.
4. Isolate solutions into small auditable commits; annotate uncertain algorithmic claims and benchmarks; preserve non-destructive fallback when unsafe.
5. Report status with proof: `IDEA`, `PROTOTYPE`, `STATIC-VALIDATED`, `BLENDER-RUNTIME-VALIDATED`, `BENCHMARKED`, `STABLE-CANDIDATE`.

## GitHub build-status record

Every development update published to GitHub must also update the relevant handoff or checkpoint with the exact source checkout, build directory, install directory and executable path; branch and source HEAD; embedded executable hash when it differs from HEAD; build timestamp, Visual Studio/toolset and relevant GPU options; features included; tests actually run and their scope; and checks still pending. Link the published GitHub branch. Never imply that a post-build commit is embedded in an executable: record when a binary was compiled from a modified working tree before the final documentation commits. Keep local logs, temporary `.blend` files and build artifacts out of Git.

## Useful paths
- `scripts/startup/sculpt_extended_integrated/masked_remesh.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_topology_mask.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_shape_v2.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_surface.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_transition_uv.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_transition_build.py`
- `scripts/startup/sculpt_extended_integrated/symmetry_reference_preview_transition.py`
- `scripts/startup/sculpt_extended_integrated/reference_native_snap.py`
- `source/blender/editors/sculpt_paint/mesh/sculpt.cc`
- `doc/sculpt_extended/tests/pre54_symmetry_remesh_regression.py`

The existing masked remesh is **local BMesh surface remesh**, not a volumetric voxel remesher. Do not promise volume fusion without adding a separate algorithm. The existing Multires Symmetrize transfers detail but **does not rewrite topology**; keep those operations distinct.
