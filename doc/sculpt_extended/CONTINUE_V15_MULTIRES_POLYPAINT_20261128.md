# Continue Sculpt Extended V15: Multires, extraction, Polypaint

Status on 28 November 2026. Work only in `integration/sculpt-extended-multires-polypaint-v15` at `C:\BlenderDev\blender-physics-v15`. The VS2022/v143 build is `C:\BlenderDev\build-physics-v15`; the V15 installation is `C:\BlenderDev\install-physics-v15`. Do not edit the stable build, `main`, or the D15 Preserve UV branch/worktree as part of this integration.

## What is implemented

- The historical Multires split/separate source remap and Sculpt Layer preservation are in commits `75af8b8cc6e` and `d964433b1e0`. Inspect these commits before changing separation. The documents elsewhere in this tree also contain proposals that are not implemented fixes.
- HR mask and Face Set extraction was introduced in `29791d8719e`. The native Face Sets > Extract Face Set command already routes to the HR data on the supported Multires path; keep that command and behavior.
- Multires Polypaint allocation and factor-collection changes are in `4e09313ab6a`, `944d0fd43f0`, and `5fee98cdeed`. Read `POLYPAINT_CHECKPOINT_20261119.md` for earlier measurements, which do not measure every later change.
- The current menu integration keeps the ordinary Mask > Mask Extract command. On a Sculpt Mode Multires object with active grids, it extracts the HR mask. HR Face Set masking and brush/visibility/gesture actions are placed in the ordinary Mask and Face Sets dropdown menus (`scripts/startup/bl_ui/space_view3d.py`). No additional Face Sets panel is required. The separate HR extraction operator remains available for scripts and regression tests.

## Source entry points

- `source/blender/editors/sculpt_paint/mesh/sculpt_mask_extract.cc`: native Mask Extract dispatch and its context-sensitive popup; native Face Set Extract dispatch.
- `source/blender/editors/sculpt_paint/mesh/sculpt_multires_hr_extract_v05.hh`: HR grid extraction and native routing helpers.
- `source/blender/editors/sculpt_paint/mesh/sculpt_polypaint_v04.hh`, `sculpt_polypaint_local_v04.hh`, and `sculpt_undo.cc`: recent Polypaint and Undo allocation changes.
- `scripts/startup/bl_ui/space_view3d.py`: ordinary Sculpt Mode dropdown menus.

## Build and verification

Use Visual Studio 2022/MSVC v143 and the existing V15 build directory. Close Blender before building `INSTALL.vcxproj`, because installation replaces `C:\BlenderDev\install-physics-v15\blender.exe`. If Blender is open, build `source\creator\blender.vcxproj` and test an isolated copy instead. Check both process name and executable path before install; never overwrite an open executable.

Run the regression scripts with the V15 Blender executable using `--background --factory-startup --python <script>`. Check the output for the explicit `*_PASS` markers and for Python tracebacks; an exit code of zero alone is insufficient. Where a script supports a blend output environment variable, set it to a temporary file outside the repository and confirm save/reopen.

1. `doc/sculpt_extended/tests/multires_split_separate_smoke.py`: split/separate, Multires and Sculpt Layers on both results; repeat with `MULTIRES_TEST_SPLIT=0` for separate-only, then save/reopen.
2. `doc/sculpt_extended/tests/multires_native_mask_extract_smoke.py`: ordinary Mask Extract on HR grids, Undo/Redo, save/reopen. Also check ordinary extraction without Multires still uses the legacy path.
3. `doc/sculpt_extended/tests/multires_hr_faceset_extract_smoke.py`: HR Face Set extraction, Undo/Redo, save/reopen. Separately test the ordinary Face Sets > Extract Face Set interactively, because it needs a viewport cursor.
4. Open the ordinary Mask and Face Sets dropdown menus in Sculpt Mode; verify the Mask Extract popup shows Multires limits and the face-set actions are visible. Check the operator's Repeat Last UI after extracting.
5. Run Polypaint at low and high Multires levels, including very large brushes and a dense mesh. Record wall time, peak memory, changed samples, and Undo/Redo/save/reopen behavior. Compare the same fixture before and after each optimization; do not use the old checkpoint timing as proof for later commits.

The final menu integration and hidden `use_multires_hr` flag compiled and installed with VS2022/v143. On that build, native HR Mask Extract, legacy fallback, direct HR Face Set extraction, split/separate and separate-only all passed Blender runtime checks. The HR extraction tests covered Undo/Redo and save/reopen; split/separate covered save/reopen. Both ordinary dropdown menus and the native Mask Extract popup opened in the GUI, and the popup showed the Multires controls. Repeat Last after extraction was not exercised. The ordinary Face Set Extract viewport interaction and dense Polypaint benchmarks remain to be checked separately.

## Next development work

1. Exercise Repeat Last after native HR Mask Extract and confirm the context-sensitive controls persist. Keep build artifacts and local test `.blend` files out of Git.
2. Expand native Face Set Extract coverage with Sculpt Layers, mask/Face Set values on both source and result, Undo/Redo and save/reopen. The existing HR smoke test does not cover all these combinations.
3. Profile large brushes at high subdivision before changing the Polypaint hot path. Focus on factor collection, per-dab temporary arrays, seam deduplication and Undo snapshots. Avoid full-grid allocation or work per dab when only a small region changed. Verify color equality and rollback at seams after each change.
4. Design Polypaint layers only after the current paint path and Undo memory are measured. Specify storage per Multires level, compositing, visibility/opacity, cross-level transfer, save/reopen and Undo limits; implement in independent commits with dense-mesh regression fixtures.
5. Keep the branch separate from D15 Preserve UV. Rebase/port only after V15 behavior is validated and conflicts are reviewed explicitly.
