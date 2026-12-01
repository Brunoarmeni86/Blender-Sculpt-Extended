# T03 transaction checkpoint

- 5cd83fbeea57: defer reset output changes.
- 9af19cbd1a33: L0 descriptor and identity validation.
- f5139292c5fd: defer L0 remap until native corner preflight.
- a72a4a66a1b6: extract companion read-only preflight.
- b6033521398e: reuse validated companion map; public entry still validates independently.

These are incremental changes, not a complete atomic transaction. Next: stage L0 deltas and identity attributes without publication, coordinate with HR ownership transfer, then add rejection/failure tests. Schema-1 remap and native quad writes remain gated. Recent reference CI and native compilation have not been verified. Existing push workflow remains configured. Audit native compilation before enabling new paths.

## E6–E9 checkpoint

- E6 `625d92666849`: read-only displacement preflight; reference run 46531741541 7/7.
- E7: existing writer validation inspected; native runtime unverified.
- E8 `2030b58d5b48`: identity companion preflight.
- L0 audit `2b52b0505382`: reject incompatible layer descriptors before publication; reference run 46536516432 7/7.
- E9 `ff7bb86f2598`: stage nonidentity binding with RAII; run 46540324507 pending at checkpoint. Identity binding path and dedicated regression tests remain open.
- No native Blender build or runtime validation; T03 atomicity not established. T04–T08 remain open.


### E12b–E12c: legacy policy and identity contract

- b920a6092814: shared legacy remap policy, eight compile-time combinations.
- 52b7cf9807e9: native coordinator uses the shared policy without changing semantics.
- b29fec5bbd87: seven reference cases exercise the actual corner identity lookup, including duplicate stored IDs, ambiguous live copies, unknown IDs and invalid inputs.
- Ambiguous live copies are counted, not assigned arbitrarily; the native coordinator excludes all copies from retention.
- Baseline b5cc1460d571: workflow 46546230134, seven jobs successful. New commits require fresh CI verification. Native build/runtime and atomic publication proof remain open.


### E13a–E13b checkpoint — 2026-12-01

- `01ae80c765eac`: guard L0 vertex identity writer acquisition, domain and span size. Combined reference status success, run [46547675878](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46547675878).
- `89d739b5bb85`: standalone L0 remap acquires and validates identity writer before publishing staged cage deltas; no preemptive removal of the old attribute. Invalid writer returns false. This is not a full rollback guarantee for attribute acquisition itself.
- E13b combined status at checkpoint: [{"context":"Polypaint reference / summary","state":"pending","target_url":"https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46548509136"}]. Dedicated regression and native build/runtime not yet verified.
- Remaining defect: shared L0–HR coordinator still publishes through the old helper; stage/validate writers before ownership transfer, avoid late refusal, and test identity, empty topology, incompatible descriptors and injected failures. Do not claim atomicity until verified.
- Continue E13c–E13e, then T04 sparse undo, T05 dirty regions, T06 CCG orientation, T07 gated quad writer, T08 cumulative audit. Keep native quad writer and schema-1 remap gated; never modify main. Check combined status, target run, Linux/Windows jobs and sanitizer logs before advancing. Preserve coverage of color equivalence, duplicates, seams, hidden, L0–HR Face Sets, triangles, Hide/Extract, Mask, pending visibility, undo and memory. Distinguish reference from native compilation/runtime. Stop development after T08 for user review, retaining CI monitoring.

### E13c checkpoint — 2026-12-01

- `e94ea6ee88d7` and `e4aad2a13ae0`: categorical L0 reader validation without domain/type adaptation. Latest reference run [46567683854](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46567683854): all seven jobs success; inspected Linux/Windows and all three sanitizer logs.
- `7c166e315a96`: reject incompatible existing L0 identity even when no cage deltas exist; CI and dedicated native regression pending.
- Shared HR publication, writer lifetime and rollback remain unresolved. No native build/runtime proof. Keep quad writer gated. T04–T08 remain open.

### E13d1 — identity HR publication

- `db72d3caccf0`: validate L0 identity writer before publishing cage deltas and staged legacy binding in the identity HR branch; release staged binding on refusal. No remove/recreate of existing vertex IDs in this branch.
- Prior HEAD `5333ef5b4149`: combined status success, run 46574331832. E13d1 status at checkpoint: [{"context":"Polypaint reference / summary","state":"pending","target_url":"https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46587409535"}].
- Nonidentity HR branch still uses old helper after grid transfer. Writer acquisition side effects and rollback not proven. Dedicated regression and native compilation/runtime pending. Keep quad writer gated; T03 remains open.

### E13d2a — nonidentity HR writer preflight

- `42462dfe3d1f`: explicitly require Corner domain on all four HR writers before grid ownership transfer. Existing size and acquisition checks retained.
- Prior HEAD `e0dae63d87e8` combined status success (run 46587428839); new combined status: [].
- No new job logs or dedicated regression executed in this iteration. Native compilation and runtime remain unverified. Old L0 publication helper remains in nonidentity path; coordinate writer acquisition and lifetime before removing it. No atomicity claim; keep quad writer gated.


### E13d2b — L0 writer preflight in nonidentity HR remap

Code commit `bdcaab9ff78eae42936724ccb1473e49dca4c9db`. Acquire and validate Point identity writer before borrowing corner storage and transferring HR grids; finish on explicit rejection paths; populate IDs only after HR remap succeeds, then publish staged base deltas. Remove obsolete destructive publication helper. Attribute creation and later allocations remain outside a proven atomic transaction. Native compilation, writer lifetime, dedicated regressions and runtime remain unverified. Keep quad writer gated. CI pending verification.


### E13e.1 — writer rejection reference matrix

Commit `083f436a6306`: 64 model cases (54 rejected, 10 accepted), including empty topology and optional L0 writer. Run 46618930328: seven jobs successful; Linux/Windows and all three sanitizer logs explicitly report the new marker. E13d2b run 46617619245 also 7/7. This model does not exercise native attribute acquisition or prove rollback. Next: share actual validation predicates with native code, audit writer lifetime and allocation side effects, then T04–T08 in order. Keep native quad writer gated.


### E13f–E13i checkpoint — 2026-12-01

- Native staging: b5565f799526 (base grids and reset bits), d75f7dd2abba (counter staging, Point rollback, writer short circuit), 17bfc0cf993a (exact metadata preflight, deferred group creation). Reference run 46625699089: 7/7, all five test logs inspected.
- E13g partial audit: nonidentity rejection finishes acquired Corner writers and discards newly created Point attribute; staged grid and counter buffers have RAII cleanup. Existing attribute acquisition can still cause COW/tagging. Counter group creation and insertion remain late operations; native pointer lifetime, insertion failure and L0/identity paths need further audit. No atomicity claim.
- E13h fc98d398b1ca: cumulative reference model with five payload families, counter and output bits; seven rejected cases and one publication case. CI pending. This does not execute native mesh writers.
- Native persistence probe 387fb44f4361 is published but not executed with Blender. Native compilation, real topology edits, fault injection, direct L0/HR displacement/color/Face Set/binding comparison and persistence remain mandatory.
- E13i checkpoint records partial completion, not T03 acceptance. T04/T05 may be prepared separately but do not integrate or enable quad writer until gates pass. Keep main unchanged.

### Native Windows checkpoint — 2026-12-01

- Build 901efcef4af8 fixes four C2672 errors (single-argument lookup_for_write_span API). Installed Windows Blender 5.2.3 LTS version output confirms exact hash. Reference run [46635815977](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46635815977) 7/7; Linux, Windows and all three sanitizer logs inspected.
- User-supplied runtime logs: four L2 smoke processes ended with Blender quit; all 14 planned markers plus T03_NATIVE_FACESET_PERSISTENCE_PASS present. Mask extract 98 vertices/96 quads; Face Set extract 25/16; extract undo/redo and reopen, pending visibility flush, masked creation, grow/shrink, material/sharp initialization and expand/smooth pass. Binary SHA256 EA0251CA2837BEED3C46638340F5D5A544831C5E01BB5A9E6D64475D5C066407. Quad preview and L0 master gates off.
- This validates the tested native paths, not combined topology-edit payload preservation or native rollback. Dense L6–L7, memory, orientation and fault injection remain open. T03 remains open; T04/T05 preparatory only. No atomicity claim.

### Native topology checkpoint — 2026-12-01

- Scripts 95f54e186237 and d124f7089437 executed on existing Windows binary 901efcef4af8. Four stdout logs (5) inspected: 18 PASS markers, four normal Blender quit markers, no traceback or assertion failure. Identity Edit Mode roundtrip, disconnected quad addition/removal, base point colors, base Face Sets and extracted HR signature pass. Quad gates remain off. This is not a new native compilation, nor proof of nonzero displacement, HR color preservation, connected topology or rollback.
- Reference run 46657905548 for d124f7089437: 7/7 successful; Linux/Windows and all three sanitizer logs inspected. PP01_REFERENCE_PASS on both platforms; cumulative model 7/1, staged ownership 3/1, writer model 54/10, color descriptors 93, smoothing 768 and undo/redo 16. Quad writer reference checks 167497 on Linux. Native quad writer remains disabled.
- Next: nonzero displacement fixture, HR color and fault-injection tests; T04/T05 native integration after validation. No atomicity claim.


### Native topology regression checkpoint
User runtime reports on Windows binary 901efcef4af8: 19 PASS markers including identity edit, disconnected insertion/removal and nonzero reshape displacement insertion. These are L2 observable geometry/category checks, not proof of atomic rollback or HR color preservation. Commit 74303f27e0cd adds removal with displacement, topology undo/redo and reopen checks; runtime pending. Quad writer remains disabled.


### Native cumulative checkpoint: 21 markers
Windows 901efcef4af8, script 74303f27e0cd: four runtime logs completed; 21 PASS markers, including T03_NATIVE_DISPLACEMENT_TOPOLOGY_UNDO_PASS and T03_NATIVE_DISPLACEMENT_REMOVE_REOPEN_PASS. L2 disconnected topology only. HR color, connected topology and native rejection remain open. Quad writer disabled.


### T08 — cumulative pre-build checkpoint, 2026-12-01

- T04: legacy mask/color index preflight and compact Face Set duplicate grid rejection published; audit 2cb287bba98c moves color snapshot validation before master activation and explicitly refuses non-Point storage on legacy Face Set Undo. This is not whole-step atomic rollback.
- T05: HR visibility projection reports changed grids; selective tagging is followed by native visibility synchronization. Actual dirty-node/GPU costs and consistency require native verification.
- T06: shared dyadic projection and orientation helpers published. Native visibility projection/import use the shared stride; categorical radial/coarse adjacency remains reference, not a fully connected native writer.
- T07: multi-grid preflight a13ec23b19e0 (run 46668866050, 7/7); sparse cell Undo reference 9b916fbff039 (run 46669141065, 7/7, Linux/Windows and all three sanitizer logs include 64 cells/16 cycles). Native shadow bridge ee9f1e275452 (run 46670121559, 7/7) invokes the reference writer from the live brush on temporary storage only; mixed Point inputs are refused. No Quad persistence, migration, native Quad Undo, or publication is enabled.
- T07.6: 625245e0e249 adds opt-in local HR Point redraw; a9e610153b16 exposes -QuadWriteShadow and -LocalFaceSetRedraw in the interactive launcher. All gates default off. Runs 46670841359, 46670882205 and 46671205257 pending at checkpoint.
- Next acceptance gate: cumulative native Windows compilation, existing L2 smoke tests, then interactive L6/L7 Mask/Face Sets/Hide/Extract and Undo/Redo, compare baseline and selective redraw, observe shadow PASS on compatible uniform grids. Connected topology and HR master metadata tests must also execute natively. No proof of native Quad persistence, retained-level protection, native rollback, or GPU speedup. Do not enable Quad publication or merge main. T08 is a pre-build audit checkpoint, not final acceptance.

### T08 — Windows native smoke acceptance checkpoint (2026-12-01)
- Windows Blender 5.2.3 LTS binary 8175f5622db0, SHA256 7B74B6AE5B4486A51696A80156837A90BDA3CDA3C0C8F72EBAC59EEFD8F18FB5. User logs from PP10_Interactive_20261201_161334_745: all four stdout logs end in Blender quit; all 23 mandatory markers present (3 mask extract, 3 faceset extract, 3 pending visibility, 14 faceset edit).
- T03_NATIVE_CONNECTED_FACE_REMOVE_PASS and T03_NATIVE_HR_MASTER_METADATA_PASS confirmed. The previous background reload SELECT rejection is resolved by explicit public Undo initialization in script e775eb885e74; launcher 6d21bfe38f5a requires the marker. Expected duplicate-name rejection remains enforced. Metadata test is not a direct retained HR color sample oracle. No C++ change needed for this correction.
- Flags: QuadWriteShadow=1, LocalFaceSetRedraw=1, QuadPreview=0, SafeWrites=0, RC2=0. No FACESETS_QUAD_SHADOW_V18 or FACESETS_REDRAW_V18 markers in four smoke stdout logs; no proof of actual brush shadow execution or selective redraw. Native Quad publication remains disabled. No dense performance claim.
- Next: existing L7 dense Mask/Hide probe with original PP08 fixture (6144 grids, side 65), then actual brush A/B redraw and isolated shadow diagnostics. Native quad persistence and combined fault-injection rollback remain open. No merge to main.

### T08 — L7 dense Mask failure and exec-path correction
- User Windows binary 8175f5622db0, fixture PP08_L7_FIXTURE.blend (SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4), level 7, 6144 grids, 25958400 samples. FIRST_TOUCH, BEFORE and FIRST JSON snapshots are identical, including mask_hash=1469598103934665603; 749 materialized color grids. No valid brush performance result. CCG build 2519.975 ms, Sculpt enter 2647.083 ms, cold viewport prepare 3592.749 ms; apparent mask strokes 40.706/42.496 ms are failed-edit timings. RuntimeError first warm stroke did not change mask; brush flush deferred. Undo/redo and Hide not reached. Wintab initialization error also observed; causal role unproven.
- Native sculpt.cc audit: invoke initializes mask layers; scripted exec did not. Commit 645c18bc4604 adds the existing mask-layer ensure before stroke/cache/Undo creation for scripted mask brushes. This is a plausible cause, not a confirmed runtime fix. Native incremental build and rerun of identical dense probe required; no changes to original fixture, no Quad publication. If still failing, inspect live CCG storage and deferred flush predicates; compare legacy mask path.

### T08 — L7 exact-level Mask Undo publication (2026-12-01)
- Windows third dense run PP10_Interactive_20261201_163911_319, binary SHA256 29AC987D5873CA6C0E44020B2DAD1483C86CE2C0FFABE9C316CB2B2B93563B20; fixture SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4. 25,958,400 samples. No deferred mask flush messages. In-place initialization 27.522 ms; first stroke 64.150 ms; warm strokes 40.713/40.696 ms; Undo 2.763 ms. FIRST and UNDONE JSON differ exclusively in protection_hash: 12675445605746014200 vs 10709207557241339940 (the SECOND hash); live mask_hash matches FIRST, hidden_samples and retained bitmap bytes zero. Redo/Hide not reached. Prior visibility fix eliminated bitmap allocation in this run. Single-run CPU operator timings, not GPU completion.
- Audit found store_mask_master intentionally skips retained top level and restore_list Mask branch only marks live mask dirty after exchange. Commit e4261a302a9a explicitly publishes restored top-level samples using existing local brush flush, with success/deferred diagnostic; lower-level independent master snapshots unchanged. Native build and dense rerun required; no acceptance claim yet. Do not weaken protection hash assertion. Wintab initialization error remains separate, unproven causal role.

### T08 — Windows dense L7 Mask/Hide acceptance (2026-12-01)
- Archive PP10_Interactive_20261201_165253_067.rar, all 18 members read. Binary SHA256 D1F3A45616E9E0954A234126D3CF36ADB1DE3722C9EC9AF8CC0BC0027201297A; fixture SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4. 6144 grids, side 65, 25958400 samples. V17_DENSE_MASK_HIDE_PASS and Blender quit confirmed. Wintab initialization error remains in stderr but did not prevent success.
- Full JSON equality: FIRST=UNDONE, SECOND=REDONE, SECOND=HIDE_UNDONE, HIDDEN=HIDE_REDONE, SECOND=SHOWN. SECOND vs HIDDEN differs only in hidden list (0 ->125648 entries), protection_hash (10709207557241339940 ->7249041383308207138) and multires_hidden_logical_bytes (0 ->33856). Geometry/color/Face Set/layer hashes unchanged. The diagnostic hidden_samples scalar stays zero even when hidden list is populated; do not treat it as a valid hidden count. In-place initialization 26.720 ms. Mask master Undo and Redo publication markers nodes=24; Hide/Show and Hide Undo/Redo publication markers confirmed; no deferred flush messages.
- Single-run operator CPU timings ms: first mask 61.882, initial show 1.477, clear mask 7.186, warm mask 38.463/39.178, mask undo/redo 6.856/3.169, hide box 53.341, hide undo/redo 15.549/16.657, show all 2.101. Not GPU/frame latency or repeated benchmark. Native Mask/Hide L7 acceptance on this fixture passes. Next: repeat 23-marker native smoke on current binary, interactive L7 Face Sets brush/gestures and selective redraw A/B with shadow separately, then persistence, lower-level and fault-injection checks. No Quad publication or main merge.

### T08 — Diagnostic cleanup after dense acceptance
- 2f14fe069187 counts hidden_samples from the already-emitted live hidden indices regardless of optional protection probe; protected color hash and other gated counters unchanged. cd2d2dbcc2d4 adds mandatory equality with hidden list length in dense probe.
- 82f209e8dae6 adds explicit BLENDER_TEST_SKIP_WINTAB=1 early bypass before vendor DLL load; e29ce2f04471 exposes -SkipWintab, records/restores process environment. Default remains native tablet initialization. This is benchmark isolation, not a repair of the vendor DLL or proof of working pressure. In Automatic mode absent Wintab uses WinPointer; explicit Wintab mode must not be used with this bypass for pen tests.
- Pending native compilation, repeat dense smoke and verify HIDDEN hidden_samples=125648 for same footprint, SHOWN=0, exact undo/redo, no Wintab initialization error with opt-in. Repeat native smoke and interactive Face Sets separately with normal tablet preferences. No change to validated Mask/Hide algorithms.

### T08 — Diagnostic cleanup native acceptance (2026-12-01)
- Archive PP10_Interactive_20261201_174338_791.rar, all 18 members parsed. Binary SHA256 30B0CEA491D9948D454588D624B51D762E8C613EA5BCDA60CAD04F6404548491; fixture SHA256 unchanged 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4. V17_DENSE_MASK_HIDE_PASS, Blender quit, stderr empty, BLENDER_TEST_SKIP_WINTAB=1, protection probe=0. Hidden count equals list length in all ten snapshots; HIDDEN/HIDE_REDONE=125648, all other snapshots=0. Full JSON equality FIRST=UNDONE, SECOND=REDONE, SECOND=HIDE_UNDONE, HIDDEN=HIDE_REDONE, SECOND=SHOWN. SECOND vs HIDDEN differs only in hidden list, hidden_samples, protection_hash and hidden logical bytes (33856). No weakening of integrity gates.
- Single-run timings ms: first mask 72.018, initial show 1.653, clear 7.245, warm 39.156/38.294, mask undo/redo 3.656/3.446, hide 54.400, hide undo/redo 15.271/19.440, show 2.340. No proof of performance regression or improvement from single runs. Wintab isolation confirmed, vendor driver repair and tablet pressure not established.
- T08 dense diagnostic acceptance complete for this fixture. Repeat cumulative 23-marker native smoke on current binary before T09 interactive Face Sets; no native Quad publication, no main merge. T09/T10 proposed next, pending native Face Set correctness and actual brush measurements.

### T08 — cumulative Windows native acceptance on dense-validated binary (2026-12-01)
- Archive PP10_Interactive_20261201_175339_683.rar: 14 members extracted using libarchive. Binary SHA256 30B0CEA491D9948D454588D624B51D762E8C613EA5BCDA60CAD04F6404548491 matches the preceding successful L7 dense test. All 23 required markers from smoke_plan.json present (3/3 mask extract, 3/3 faceset extract, 3/3 pending visibility, 14/14 faceset edit); all four stdout logs end in Blender quit; all four stderr files empty. Only expected duplicate color master name rejection in stdout. No deferred flush or traceback found.
- Flags: SkipWintab=1, InPlaceMaskInit=1, LocalRedraw=1, QuadWriteShadow=0, RC2=0. This is native smoke plus previous L7 Mask/Hide acceptance, not proof of interactive Face Set brush performance, all-level persistence or native quad storage. Blend contents not independently inspected. T08 test checkpoint accepted within that scope; propose T09 interactive Face Set correctness and T10 quad integration after explicit review. No main merge.

### T09.1–T09.2 — Native HR stroke/gesture initial consolidation (2026-12-01)
- Start from validated T08 checkpoint 11f6bc2ba676. Audit native Draw Face Sets, retained point writer, gesture selection, picker and Undo registration. Existing V18 swept capsule already has shared PBVH/narrow-phase eligibility, defaults OFF; no change to default or Quad storage. T09.2 8816bfbb0e23 skips retained master traversal when no live factor strictly exceeds threshold; 2952a3401fd1 adds actual swept eligibility to each HR brush audit. Brush Undo still conservatively captures all candidate nodes before calculating factors; selective brush capture remains open.
- 6f1f6d418551 fixes HR gesture worker-side push_node shared StepData metadata race risk: compute selection factors in batches of 32 nodes, serial-register selected nodes using push_nodes, then parallel write. Strict threshold matches writer. Staging bounds node count, not absolute bytes; large node payload and overall Undo memory still require native measurement. No whole-operation atomicity claim. Other native gesture/brush routes not altered.
- 9a2c6d8483c8, d3b653b2ceb80, a88dff5e2a94 add opt-in -DenseSmoke -DenseFaceSetSmoke regression: previous Mask/Hide checks unchanged, prime native Draw Face Sets, sparse scripted stroke, front-face Box, changed retained Face Set hash and exact Undo/Redo with other domains unchanged, require HR changed-master and gesture capture markers; when -FaceSetSweep requested require actual sweep=1 marker. This does not yet measure continuous coverage, opposite-surface selection, seam equivalence, L0-HR or quad display. Native build and run pending. Do not equate reference CI with Blender compilation.
- Next T09.3 Picker and continuous Grow/Shrink; T09.4 smooth boundary native behavior; T09.5 Lasso/Line and front-face coverage; T09.6 L0-HR consistency; T09.7 triangle artifacts; T09.8 Hide/Extract; T09.9 cumulative acceptance. Keep native Quad writer disabled, no main merge. T08 binary remains usable; compile once a meaningful cumulative T09 checkpoint is ready.

### T09.3–T09.4 — Picker and synchronous multi-step boundary editing
- ab5cb518fe65: HR cursor lookup refuses hidden or invalid CCG samples; native boundary edit invoke ensures random-access data, requires a valid hit and positive ID before execution. Picker modal itself is not yet redesigned; two-click behavior needs live verification.
- 26974ebd897d: native HR boundary_steps (1–16, default 1) for Grow/Shrink/Smooth; reuse existing growth frontier, stage subsequent Shrink/Smooth decisions against previous-pass state before changing any staged IDs. Majority smoothing excludes coincident duplicates from neighbor votes (adjacent.unique()); legacy Grow/Shrink retain duplicate connectivity. Drop net-unchanged stages before Undo. 0bf06cece2a3 expands frontier candidates across coincident CCG copies. Actual equivalence across nonmanifold seams and mixed masters, budget/performance at L7 and visual improvement remain unvalidated. No claim of full atomicity or real-time drag.
- 658e93562400, 711d23a7d22c: procedural native equivalence checks for multi-step Grow vs topology expansion, Shrink/Smooth vs repeated one-step operations, primed patches; b65532cbf53d requires T09_NATIVE_BOUNDARY_MULTISTEP_PASS (24 total markers). 22e3aa5fd26d adds explicit-ID four-step commands to menu. Tests not executed natively yet. Existing T08 smoke baseline remains valid only for prior binary.
- Reference CI for previous checkpoint 0a53b28d4999 successful (46699054498); new commits pending at time of review. Next: review actual multistep results and nontrivial smoothing oracle; true drag interaction with cancellable preview and one Undo transaction; T09.5 Lasso/Line and surface selection, then L0-HR bridge, triangle artifacts and Hide/Extract. Keep Quad persistent writer off. No main merge. No compilation requested yet.

### T09.3/T09.5 — Native boundary drag and gesture preflight (2026-12-01)
- Retrospective reference CI 46700283308: 7/7 jobs successful, including Linux, Windows, ASan, TSan and UBSan. Previous multistep and cumulative test commits report success (46699890745 and 46700067253); these workflows do not compile Blender or execute the Python native smoke tests.
- 336e39efc9b6, 8c9b0e973e89: drag distance mapping 12 horizontal pixels per pass, 0–16 steps, symmetric direction, reversible count and safe extreme integer coordinates. Run 46704037574 7/7; logs confirm FACESETS_T09_DRAG_STEPS_PASS cases=7 on Linux, Windows and ASan. 2752ef4702eb implements native modal click-pick-drag-release; 49cc84d85728 declaration, 7e05d6bdd859 registration, a43d79f47c4c menu. No master changes during drag, numeric preview only, cancel without Undo mutation, release uses existing staged boundary edit. Highest retained level only. Native compilation and manual modal cancellation/commit validation pending. Full live geometric/category preview and performance at L7 remain open.
- 9aabbb6653748 preflights native HR gesture sample/normal/mask/visibility layout, local single-user object, Global Undo and no active stroke/filter. Rejects nonfinite and zero normal dots for HR front-facing selection; not an occlusion/depth-buffer test. Existing Line default Front Faces Only=false verified. 3d6610026b57 adds Box/Lasso/Line exact Face Set hash Undo/Redo checks with unchanged positions/color/mask/visibility/layer invariants on L7; 56680d19993 requires T09_DENSE_FACESET_GESTURES_PASS. Confirmed Lasso RNA uses loc[2] and time, Line RNA xstart/ystart/xend/yend/flip. No independent back-surface oracle yet. Latest run 46704511989 pending at review.
- Next T09.6 lower-level and L0-HR coherent master writes, retained fine protection and Undo; T09.7 categorical draw/triangle artifact audit; T09.8 Hide/Extract; T09.9 cumulative native compile and repeated tests. Existing T08 build remains validated within its previous scope. Native Quad persistent publication disabled. No main merge.

### T09.6–T09.7 — Legacy L0/HR bridge, retained protection and categorical draw experiment (2026-12-01)
- Previous checkpoint bc8fd1a5bace reference CI 46704750015 successful. 3c1afe28e25c, 1a907ebe401d, 9fdd12bc455f share conservative retained grid mask/visibility protection between brush and lower-level HR gestures when SafeWrites enabled; reject unsupported or dirty retained layouts before writes. Conservative whole-grid skip, not exact per-footprint fine protection. Reference CI 46705490885 successful.
- 196c43eb6b32, b63baba0baac share legacy L0 master bridge eligibility. d2295ef2b281 extends existing L0Master opt-in route to gestures on an already prepared, validated single local legacy master: capture retained master Undo, skip entire protected base polygons, update base IDs and retained corner grids, register base Undo before parallel writes. d5fe0fc1bf3e propagates gesture capture failure, emits changed-node marker. Existing L0 master capture still covers all corners for gestures; optimization pending. No general L0 Grow/Shrink/Smooth/visibility convergence or mixed-ID projection policy yet. 437bf79cc1d9 and cee41b496137 reject mismatched Face Set point and displacement domains before RC2 visibility bitmap indexing or native Undo. This is safe refusal, not cross-level visibility remapping. 
- 91aa70519188 adds checked duplicated vertex budget (compile-time fixtures); 050634160185 adds opt-in categorical quad display with shared VBO/IBO layout eligibility and one sampled point ID per duplicated quad, keeping smooth normals and legacy persistent data. 24ce244468f4 exposes -QuadLayoutT09 and -QuadLayoutMaxVertices (default 16777216, maximum 134217728). Reference runs 46705550796 and 46705620140 successful. Default budget rejects 6144 grids side 65: 100663296 duplicated vertices, approximately 4x point layout. This is a read-only bounded draw experiment, not a memory-efficient L7 solution or a true quad master. Do not raise budget for L7 without measuring RAM/VRAM; still need GPU visual verification and efficient per-primitive categorical representation.
- bdb9d4fd9ffb, 97e58b4d035b extend optional native dense probe with -L0Master L7→L0 Box write, exact L0 Undo/Redo, return L7 and retained Face Set hash checks, mandatory T09_L0_HR_ROUNDTRIP_PASS plus actual L0 changed-node marker. Native compile/run not yet performed; reference CI 46706117442 and 46706319826 pending at review. Existing 24-marker smoke and dense gesture tests remain required. No main merge or Quad persistent publication.
- Next T09.8 audit Hide/Extract categorical and visibility paths, then T09.9 cumulative build/validation. Retain flags off by default until native results. Remaining: precise back-surface occlusion, true live drag preview, all-level boundary operators, L7 efficient quad display, native persistence and performance benchmarks.

### T09.8 — Persistent Hide optimization checkpoint (2026-12-01)
- 916832e6f820 adds reference compact quad primitive pairing with hidden and coarse draws; reference CI 46714476077 successful. Native GPU integration remains open.
- 861cd54e4cac uses bulk bitmap writes for uniform retained Face Set grids and Show All, skips nonmatching uniform grids for Hide/Show Active, and avoids redundant writes to nonmatching mixed samples. ddbf27ab9ae8 preserves unused tail bits exactly by bulk-writing complete words and processing the partial final word individually. Persistent representation and Undo ownership unchanged.
- Reference CI at checkpoint: ddbf27ab9ae8 run 46715059398: in_progress; 861cd54e4cac run 46714981835: in_progress.
- Native compile, bitmap equivalence regression (all modes, uniform/mixed grids, tail bits), L7 Hide timing and exact Undo/Redo still required. No claim of measured speedup. Global persistent projection, visibility synchronization and Undo snapshot costs remain; audit pending visibility before HR Extract and validate native extraction without mode switch. Keep opt-in flags and no main merge.

### T09.8B/C — Visibility projection and additional PBVH invalidation (2026-12-01)
- ed3ccf3c7f54 scans retained visibility by words; bbf599b94d25 applies tail-safe bulk writes to native global Show/Hide. Reference CI 46715783979 and 46715827521 passed.
- 0a7c73c4bb9c fast-paths uniform exact-level CCG visibility and implicit base-face visibility, retaining sampled lower-level and mixed-grid behavior; changed-grid reporting preserved. 3f18b525deba shares padding-safe word classification with retained protection.
- 0f7a6db3c539 tags only additional PBVH leaves changed by persistent projection, preserving tags from native grid_hide_update/Show All and global fallback. Base visibility synchronization and persistent Undo snapshot remain global. Newly allocated live bit arrays conservatively mark every grid. Native compilation, index-buffer correctness, Undo/Redo and L7 timings are not validated yet. No measured speedup claimed. Pending Extract and all-level boundary operators remain open.

### T09.8D/E — HR Extract publication and opt-in V17 coarse boundary projection (2026-12-01)
- f042aad61692 accelerates legacy exact visibility publication before HR Extract with sparse visible grids, uniform bitmap bulk writes and differential mixed writes. b23c906dcf84 skips retained fine expansion when the sampled coarse visibility is unchanged. Reference CI 46718325446 and 46718368589 passed. This does not establish that the native Pending Visibility regression is resolved; Hide -> Create Visible Face Set -> Extract, without manually leaving Sculpt Mode, still requires a native test.
- 14f090de442f protects unrelated retained categories in RC10 coarse boundary edits; 3f7220241f19 conservatively skips mixed retained faces in L0 RC10 boundary edits. Reference CI 46722697525 and 46722750225 passed. RC10 L0 remains separate, not a unified V17 L0 implementation.
- 7ee85c2ef94e introduces opt-in BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09=1 for V17 Grow/Shrink/Smooth Boundary and topology/curvature expansion at compatible intermediate CCG levels. Coarse staging samples retained IDs at aligned grid points; before live publication it lifts decisions to retained resolution, changing only the original sampled category in each footprint. Entire retained grids with Mask/Hide are conservatively protected; dirty mask/visibility or incompatible retained layouts are refused. Budget estimates include retained staging and dense Undo payload. Existing Undo code captures retained master resolution, but exact restoration is not yet demonstrated for this new path. Reference run 46724172757 in progress at review.
- Acceptance gates: native compile, nontrivial L7 -> L3 Grow/Shrink/Smooth edits with full retained ID hash before/after, exact Undo/Redo hashes, return to L7, unrelated category and protected-grid invariants, unchanged geometry/colors/masks/visibility/layers, save/reopen, multi-step comparison and L7 regression. Add explicit coarse native test and runner flag; verify protection semantics and memory estimates before enabling by default. L0 V17 boundary operations and coarse modal drag remain open. Efficient per-primitive Quad GPU display, selective visibility Undo, live preview and true back-surface occlusion remain open. No full native compile or benchmark performed for these commits; no main merge. Keep experimental flags opt-in. Proceed with cumulative compile, native tests, then cleanup once implementation gates are ready.
