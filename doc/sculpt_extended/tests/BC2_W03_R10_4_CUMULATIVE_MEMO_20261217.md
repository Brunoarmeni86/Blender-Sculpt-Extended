# BC2 W03 — R10.4 cumulative technical memo
Checkpoint: 2026-12-17. Diagnostic branch audit/bc2-w03-e2-runner, PR #29.
Scope: interaction campaign, not production release qualification.

## Evidence and implementation history
- J5.3 static plan: 71 configurations, 225 planned executions; commit 3279a3fda3d5; CI 50158524495 reported successful.
- D1 cache/startup composability: 55224065b1f6.
- D2 Mask and Polypaint: ee3de3fb54cd, 82b4560dfb42.
- D3 compact draw, layer commit, shape keys: 36fb06fa3b75, 55bef50b5552, aae3c9bb6247.
- D4 shared session: 56f2132c47aa, fab0bf405026, 586a03b8ec6c, e6e0e76510ac, 61b628d04f50.
- D5 logical boundary receipts: 28ea6073072a, 75ed20bf8510.
- Hardened receipt verifier, campaign runner, private fixture copies and negative tests: 0c791aba3a03bb791ccef183c41857625e7eb83b.
- CI 50160909822 confirmed completed/success (BC2 W03 Python audit). Local verification previously reported 13/13 new Python tests passing. Neither is native qualification.

## Candidate inventory
| Case | Area | Controlled candidate |
|---|---|---|
| R01 | Layer weights | BLENDER_SCULPT_WEIGHT_MULTI_CACHE |
| R02 | Sculpt startup | BLENDER_MULTIRES_STARTUP_REUSE |
| R03 | Mask direct | BLENDER_MULTIRES_MASK_DIRECT_V01 |
| R04 | Mask parallel initialization | BLENDER_MULTIRES_MASK_PARALLEL_INIT_V01 |
| R05 | Mask combination | R03 + R04 |
| R06 | Polypaint sparse Undo | BLENDER_PP07B_SPARSE_UNDO_V01 |
| R07A/B/C | Compact draw | BLENDER_SCULPT_V4_COMPACT / HALO / AVOID_DUPLICATE |
| R08A/B | Layer commit | frame cache / parallel work |
| R09/R09A/R09B | Shape keys | displacement / prepared data / adjacency |

Registry is authoritative for exact flag spellings and combinations. No candidate is promoted by this memo.

## Workload knowledge
R01 exercises three populated layers, three cycles of change/restore, checking surface effect and protected channels. R02 performs five Object/Sculpt reentries with snapshot parity. Mask exercises first touch, warm strokes, Undo/Redo and inversion; cold allocation needs native evidence. Polypaint exercises two strokes and exact Undo/Redo snapshots; sparse route requires counter evidence. Compact currently admits ordinary smooth Mesh PBVH only, not Multires or BMesh. Commit exercises four real strokes/commits, protected channels, Undo/Redo, mode and optional level transitions. Shape Key exercises static value cycles, temporary animation, explicit Undo/Redo and save-copy; reopening and interactive Undo remain unverified. Adjacency route witness remains unverified.

## BASE campaign
Run bc2_w03_interaction_campaign.py; see BC2_W03_INTERACTION_CAMPAIGN.md for command and fixture requirements.
Five repetitions per domain: MULTIRES 5 workloads/session, MESH 1, SHAPEKEY 4. Total 15 processes and 50 workload invocations. Sequential GUI execution, rotated domain order, private fixture copies, source/executable hashes, all registered candidates explicitly zero before process initialization. No in-process flag switching. Separate self-contained fixtures; Multires and Shape Key require three populated layers, Shape Key static relative key, Mesh ordinary smooth topology.
Host verifier checks expected workload count/order, PID, pinned build, finite timing, receipt path/hash/status, logical resource boundaries and inter-step continuity. Missing, duplicate, tampered or incomplete evidence is rejected. Original fixture hashes checked. Reports retained on failures. REVIEW_REQUIRED is not PASS. Dry-run is not native execution.

## Limits and open risks
RNA pointers, session UID, names, topology, users, modifiers and shape-key counts are logical observations only. They do not prove CCG/PBVH ownership, cache continuity, absence of native aliasing or correct allocator lifetime. Undo may legitimately replace pointers; logical identity must survive. Workloads mutate disposable state, so cross-workload compatibility must be established natively. Per-workload snapshots do not establish comparative ON/OFF parity. Repeated log labels require step-scoped extraction. Missing telemetry is unknown, never zero; device GPU memory is not process GPU memory. No automatic performance threshold established. Native BASE campaign has not been run/verified at this checkpoint. The 225-run matrix remains blocked.

## Next gates
D6: implement stress and negative paths, cache invalidation/continuity witnesses, CCG/PBVH rebuild/retirement and ownership checks, protected-channel continuity, scoped native logs, CPU/GPU telemetry and repeated Undo/Redo. Test failures and recovery without silent skipping.
D7: cumulative aggregation, require complete native evidence, matched source/fixture/build, exact or explicitly justified numerical parity, route witnesses and compatibility admission before enabling candidate combinations.
J5.4: execute Windows native campaign with pinned executable and disposable fixtures; review BASE first, then qualified ON/OFF and combination runs. Preserve raw receipts, logs, hashes and timing distributions.
J6: stable build only after correctness and regression gates, with reproducible provenance and explicit approval of promotion.
No production C++ changes, default flag changes or merge authorized by this memo.


### FIX07 native evidence and FIX08 follow-up (2026-12-17)

- FIX07 report: `BC2_NATIVE_FIX07_20261217_230008.zip`; build `28ef5e143fea`; executable SHA256 `581862c1a5e88c651c8ffb87f4840adbce8cfc913fe49a79192c1a47c710200c`. Three processes; six workloads completed review-required, two failed, two blocked; source fixtures unchanged. No promotion.
- Mask: double arbitrary inversion changed only mask/protection hashes; inversion Undo/Redo and the 0.25/0.75 exact control matched. Pinned `sculpt_polypaint_blur_v01.hh` and `sculpt_polypaint_v04_probe.hh` expose read-only EXPORT (cap 1,048,576); `paint_mask.cc` uses `1.0f - value`. FIX08 checks every exported live mask sample against its native byte hash and the float32 formula, with retained payload/hash correspondence recorded separately. Original strict failure is not waived.
- Ordinary mesh Draw: context fixed, coordinates bitwise restored on Undo and Redo; raw vertex normals differ after Undo. FIX08 compares raw, updated, evaluated and detached reconstructed normals; no arbitrary tolerance applied. Detached reconstruction is not an independent proof of native PBVH ownership.
- Separate BASE Polypaint and Commit diagnostics use fresh fixture copies and all 13 candidates set to zero; not shared-session evidence. FIX08 code head `1cfcefd06ebb0b30baa0c9b659175ddcdc3c1d49`; 59 local Python tests passed, including tail dry run. Native FIX08 and latest CI pending. The 225-run candidate matrix remains blocked.
