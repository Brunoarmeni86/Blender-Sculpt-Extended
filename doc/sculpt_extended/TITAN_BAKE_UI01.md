# TITAN-BAKE-UI01

Approved direction: native executable, no external launcher. Preserve existing OBJECT_OT_bake_multires_multipass Python contract and qualified bake algorithms.

## Implementation sequence
A: custom dialog with geometry outputs, conditional Polypaint and advanced settings.
B: map selection, global resolution and per-map overrides; preserve existing image targets.
C: explicit new/existing target mode; preflight all used materials, avoid overwriting existing nodes/images by default; rollback newly created resources on setup failure.
D: UV and color attribute selectors.
E: UDIM single/automatic/manual modes. Discover occupied tiles using polygon coverage, not vertices alone; handle boundary crossing, invalid/negative UVs and sparse tiles. Reuse existing tiled images only after validating tile inventory and dimensions. Create tiled targets without modifying existing assets implicitly.
F: audit existing UDIM streaming/fusion paths before admission; bounded memory, tile-local temporary release, shared geometry where safe, exact output equivalence. Progressive export/resume only with validated manifest and atomic file publication.
G: GUI preflight, memory estimate, actionable errors, preserve legacy operator calls.
H: compile, native defaults qualification without environment overrides, GUI smoke, single/multipass/Polypaint and sparse/cross-boundary UDIM comparisons, cancellation and rollback, 512 then bounded higher-resolution tests. Independent portable startup and publication before cleanup.

## Checkpoint UI01-B / C (first stage)
Source: b3ca47d1bacee9771d34e4f712698fe6923bb163, branch release/bse-final-portable.

- A implemented: native dialog.
- B implemented in source: independent Normal, Tangent Vector, Object Vector and scalar Displacement checkboxes. Default square resolution 2048; per-map integer override 64–16384, 0 inherits. Existing image destinations keep their dimensions. Polypaint retains independent resolution overrides.
- C first stage implemented in source: explicit new/existing mode. New geometry targets are independent float RGBA non-color data images, one atlas per map across used material slots, including an object without a material slot. Existing materials/nodes/images are not modified by new-target creation. New targets are discarded if geometry setup/bake fails; after successful geometry bake they have fake users and must be saved or packed by the user. If subsequent Polypaint fails, completed geometry outputs remain available. No automatic node insertion or image packing yet.
- Legacy EXEC_DEFAULT named-node requests retain the existing target selection semantics; mixed bake preflight is extended to new geometry images. The preliminary memory estimate includes 64 bytes per requested pixel, not the evaluated geometry allocation; Windows available physical RAM is consulted and a reserve retained. This screening does not certify high-resolution safety.
- Automatic targets currently support only tile 1001; UVs outside the unit square are rejected. Existing tiled images follow the prior tile-aware path. No new automatic/manual UDIM allocation, UV selectors, streaming or GUI fusion default qualification in this checkpoint.

Status: source published, not compiled or runtime-qualified. Next D/E: UV and color attribute selectors, correct occupied UDIM tile discovery, tiled image creation and validation; C remaining: explicit optional node insertion. H: qualify actual executable and mixed resolution maps, new/existing modes, rollback, legacy Python calls, no-material case and UDIM. Existing UDIM experimental flags remain unqualified for default activation. BUILD10 protected; no merge to main.


## Cumulative checkpoint — ff945273 (uncompiled)

Published source changes: automatic UDIM discovery (550cd7b), occupied range selection (fce561a), Polypaint UV and attribute selectors (2f3eb59, 3d2fcdf), private-cage geometry UV selection (65d26a6), optional unconnected geometry image nodes (3539f92), conservative native tiled streaming (55eb257), experimental reference and array retention (03c9e22, 4da49d5), estimated retention budgets (cc18f6d, f90139a), opt-in resolution grouping (f1d9f5e), discovery and memory diagnostics (ff94527).

Admission remains pending: compile all changes; verify native RNA and node APIs, private cage UV propagation through subdivision and margins, material selection preservation, UDIM range coverage and scalar normalization, mixed-resolution output equivalence, cache lifetime and cancellation. Experimental fusion/reference/array flags remain off by default. Existing native profile switches SERIAL_UV_UPLOAD_FIX12 and UV_OWNER_FIX14 still require source audit. Memory estimates are not peak process bounds. GUI fusion eligibility must be verified (existing fusion group has a background-only gate).

Qualification: compare explicit legacy profile with native defaults in a clean environment; use 512 px first, sparse and cross-boundary tiles, all four geometry maps and Polypaint, mixed resolutions, invalid inputs, rollback and direct executable startup. Record per-map hashes, elapsed time, peak RAM and cache hits. Only after passing advance to bounded higher resolutions and portable publication. Preserve BUILD10; no automatic Actions or merge to main.


## FIX07 freeze and cumulative release qualification — 2026-12-31

Freeze baking optimization at source `23ee20309cc0edb9d711df5f92585a1564131978`. Compile run 52959276089 PASS; Q01 run 52962233637 PASS, 12 sessions, 108 numeric comparisons, empty diagnostics, BUILD10 unchanged. Native/ON throughput ratios: seam 95.94%, overlap 113.04%, mixed 99.69%; single repetition at 512 px, not release certification. Preserve FIX16/FIX06/FIX07 references until qualification. Process-stable cached switches must be configured before first use.

Release gates: repeated baking at representative resolutions, GUI generated images and nodes, per-map resolutions, UDIM and scalar normalization, cancellation and rollback, ordinary subdivision, Sculpt Layers and Undo/Redo, Sculpt/Object Mode performance and memory versus protected BUILD10. Keep HIP/HIPRT/CUDA/OptiX enabled; inspect CMake configuration and packaged libraries, enumerate Cycles backends; AMD hardware rendering remains unverified on RTX 3080. Normalize HIPRT install path without disabling backend. No custom launcher. No merge to main. Publish portable ZIP only after qualification; retain minimal JSON/text evidence and clean large temporary artifacts only after release verification.
