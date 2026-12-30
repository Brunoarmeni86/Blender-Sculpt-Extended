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

Status: roadmap approved; UI/UDIM implementation pending. Existing UDIM experimental flags remain unqualified for default activation. BUILD10 protected; no merge to main.
