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
