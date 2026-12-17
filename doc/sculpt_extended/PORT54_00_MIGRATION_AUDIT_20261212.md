# PORT54-00 — pinned migration audit (2026-12-12)
Status: initial source audit; NOT a Blender 5.4 port or native qualification.
User authorized beginning the separate 5.4 development track. Keep CLEAN/FIX01/FIX02 and all active Windows worktrees unchanged.

## Pins
- BSE donor: 361abc4c6c830cef81088fc4953ddbbe53566430 (fix/stable01-clean-staged-equivalence, 2026-12-11 22:44 UTC; FIX02-B3 shadow, NOT release approved).
- Official comparison snapshot v5.2.3: e13b728c6880d3084d9d57c30031ed5df8b39dee. Exact shared ancestry not established; verify locally before attributing differences or generating patches.
- Official target: cb2693cfa64ec17e028002694d11d864c3442bce (blender/blender main, 2026-12-11 22:27 UTC). BKE_blender_version.h confirms 504, patch 0, alpha, file subversion 14. Donor confirms 502, patch 3, release/LTS, file subversion 47.
- XPERF: ff485d6fc555464dc001ba6de6895f940e00da96.
- EXTREME: 4982132b3082481d04ecbc0b453d4b9defd6ff02.
- CLEAN reference: f2e03bf23fa6ceaa1769ddb21e083c3b71e9dc37; release gates remain in original branch.
Official target is not yet available as an object in BSE through the connected API (404); cross-repository compare also refused. This audit branch intentionally starts from the donor, not upstream.

## Initial triple source observation
Lines counted from fetched text including terminal split line; not conflict counts. All seven paths differ in all three trees.
| File | Official 5.2.3 | BSE donor | Official 5.4 |
|---|---:|---:|---:|
| draw/intern/draw_pbvh.cc | 1976 | 3588 | 3799 |
| blenkernel/intern/pbvh.cc | 2641 | 3260 | 2577 |
| blenkernel/intern/subdiv_ccg.cc | 1596 | 4280 | 1607 |
| blenkernel/intern/subdiv_eval.cc | 401 | 567 | 545 |
| makesdna/DNA_modifier_types.h | 3526 | 3681 | 3520 |
| editors/sculpt_paint/mesh/sculpt_undo.cc | 2608 | 6719 | 2611 |
| editors/sculpt_paint/mesh/brushes/smooth.cc | 303 | 1161 | 369 |

Draw target uses Buffer and shared/scratch VBO paths for positions, normals, mask and face sets. Do not transplant donor per-node VBO implementation wholesale. Audit allocation ranges, buffer relocation, attribute dirty routing, visibility, fence/lifetime and actual GPU bytes. Preserve target behavior as baseline. No claim that all future upstream MDI, meshlets or culling work is implemented.
CCG and Undo target file sizes are close to official 5.2.3, but this is not evidence of compatibility. Full function-level dependency review required. Subdiv evaluator has substantially changed upstream; do not overwrite.

## Order and promotion
P00: run three-tree inventory; verify ancestry, identify additions/deletions/renames and actual overlapping hunks. Local tool port54_inventory.py is a snapshot inventory, not merge simulation; no source checkout, no compilation, no tracked modifications. It fetches pinned upstream Git objects only when explicitly requested. Test locally; output JSON/TSV outside tree. If official v5.2.3 is not donor ancestor, find true upstream anchor; distinguish synthetic snapshot differences from BSE authored deltas.
P01: create target-native branch from exact upstream SHA after fetching it; build pristine 5.4 Windows Release separately, capture dependencies and fixtures. Do not use a 5.2 version-header edit as a port.
P02: standalone portable kernels/data structures/tests first: immutable page store, sparse journal, FP32 candidate, normal tile. Audit each current blob, dependencies, licenses, compiler flags and native ownership. Keep FP32 shadow and unresolved FIX02 protection issues unpromoted; never replace the double reference silently.
P03: migrate custom DNA/RNA/versioning, persistent IDs, layer/channel authority, Multires evaluator/CCG, independent save/reopen and Undo. Keep versioning reader compatible with actual BSE old fixtures and preserve ordinary upstream files. Do not overwrite upstream version constants. Test old files on copies; no promise of backwards write compatibility.
P04: port brush/Face Sets/Mask/Polypaint and Smooth Very Strong Classic selectively; ordinary brush parity, protected layers, GPU/CPU fallback. Separate optional physics research.
P05: XPERF on native target Draw/PBVH, topology reuse, exact regional normals, sparse commits and upload. Use source-specific adapters; no duplicate GPU buffer manager. Compare baseline 5.4, port without XPERF, and optimized port using same scenes and flags.
P06: EXTREME bounded regional provider, versioned leases, lazy materialization, exact residency. One persistent authority, no lossy master, no implicit downsampling. Only viewport-specific LOD optional. Resource refusal and rollback explicit.

## Native gates
Use separate source/build/install directories; immutable pin each campaign. Validate ordinary meshes and multires, UV/crease/poles, multilayer strength and isolation, mask/hide/paint/face sets, shape keys, undo/redo, mode/level transitions, old BSE save/reopen, standard 5.4 file open/save and full distribution. Measure actual exercised lanes, peak RAM/VRAM, subdivision wall time and input-to-visible with completed GPU work. No speed or feasibility claims before results. No merge to CLEAN.
This checkpoint adds audit docs and inventory only; no ported C++, native build, benchmark or CI result.

## 2026-12-17 — BC2 donor evidence and preservation decision

Retain historical pins above; additional tested 5.2 candidate `28ef5e143fea` is not yet a certified release or replacement donor. E01 34/36, L4/L5 complete, L6 10/12. LionSculpt ten legacy layers, L4/L5 median integrated operator speedups 4.45x/4.37x vs same BSE binary with flags OFF; L6 first two DEFAULT 29.033/27.577 s vs OFF 120.979/155.476 s. L6 OFF_V06 72/72 bitwise comparisons, 6,213,943,728 scalar components, zero coordinate/normal residuals. Preserve topology checks, exact reference comparisons and raw timing outliers; cause of outliers unverified. No upstream 5.4 performance claim.

Mandatory PERF01/MR01 carry-forward: all 17 default-enabled flags in source/blender/blenkernel/intern/multires_subdivide_flag_policy.hh (prefix BLENDER_SCULPT_SUBDIVIDE_): PARALLEL_V01, ZERO_V01, MOVE_SCRATCH_V02, COARSE_REUSE_V02, TOPOLOGY_V03, REGIONAL_V03, BASE_PHASE_V03, MASK_SCRATCH_V04, PREPARE_PARALLEL_V04, COMBINED_V05, GRID_OWNER_V06, LAST_WRITER_V07, DETAIL_CACHE_V08, ORIGINAL_XYZ_V08, DIRECT_TANGENT_V09, ZERO_SCAN_V10, SUPPORT_SCRATCH_V10. V06 priority for repeatability. Preserve semantics, diagnostics, fallback and ownership safeguards; adapt to native upstream APIs and require equivalent evidence before replacing any optimization. Integrated benchmark does not isolate all individual effects.

MR01/UNDO01/CH01: carry reduction and Join safety audit, coincident sampling, sparse layer storage, legacy zero UID semantics, persistent companions guard, master/evaluator lifecycle. Requalify persistence, HR Mask/Hidden, Undo/Redo, startup RNA diagnostics and clean native build. B43 compensated publication remains separately gated. Preserve ordinary production Draw Transport and layer animation; experimental deformation research remains excluded, as do physical brushes. Freeze 5.2 architecture; only demonstrated functional defects justify changes. Do not start migration from an uncertified candidate without recording its status.

References: [approved freeze](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/5aa5cce3ce28bbfd5e91e6c5f3956fc4cd9ded22/BC2_FINAL_BUILD_FREEZE_DECISION_20261217.md), [E01 checkpoint](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/b9c9fdf9cfd18532a342ccea85a7424117d8eaee/BC2_E01_B_COMPLETE_C_R1_20261217.md), [engineering register](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/8039ac4abf7767c2b75a2dc19d04285f6100a100/doc/sculpt_extended/PORT54_ENGINEERING_REGISTER.md). Final E01 source-integrity report pending. No C++ changes or new native 5.4 qualification.
