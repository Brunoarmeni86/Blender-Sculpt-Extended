# FULL BSE — cumulative native release qualification
Status: planned, not executed. Keep CLEAN/FIX02 immutable; Blender 5.4 port separately. Freeze one exact release candidate source SHA, executable hash, toolchain, GPU driver, fixture hashes and environment for every result. Standalone CI is not a native build or artist-workflow certificate.

## Gates (all required for claimed production scope)
| Gate | Native campaign | Required evidence |
|---|---|---|
| Q0 | Release compilation Windows VS2022, CPU/CUDA/OptiX, startup, installation | compiler/link logs, hashes, startup and clean preferences |
| Q1 | Standard Sculpt Mesh, Dyntopo, Multires L0-L7 (higher only where memory permits), brushes, arbitrary symmetry, guided voxel remesh, Smooth Very Strong | independent geometry oracle, native Undo/Redo, cancel, save/reopen, protected boundaries |
| Q2 | Layer identity, High/Axis/Low, signed strengths, visibility, active layer, Preserve Other Layers, 3/5/10 layer fixtures | exact protected payload fingerprints, reconstruction residuals and no stale PBVH/CCG |
| Q3 | Mask, Polypaint, Face Sets, Visibility independently and combined; seams and mixed topology | bitwise untouched channels, independent Undo/Redo, HR picking and hide |
| Q4 | Draw Transport mesh/CCG, translate/rotate/scale/strength, confirmation/cancel, invalidation | single transaction, no partial write, original restore, no dangling readers |
| Q5 | Keyframes/drivers, rename, frame forward/reverse, save/reopen; evaluated deform/Shape Key, UV displacement, object/world/bone mapping, live Shrinkwrap and committed projection | static-frame oracle, nonzero fixtures, exact original payload and map parity |
| Q6 | Native Multires single map: Normal, scalar/vector object/tangent, L0/intermediate/top, quad/ngon, UV seams/overlap/mirror, UDIM, byte/float, clear/no-clear, margin | baseline vs each candidate vs combined, exact pixel hashes when algorithm unchanged, coverage, reconstruction against high surface |
| Q7 | Native Bake invoke/job/cancel/kill, invalid targets, image lifetime, staged output refusal, shared images, multipass only after UI integration | unchanged uncommitted images, balanced lifetime and ID users, no source mutation, correct reports, no silent destructive fallback |
| Q8 | Cycles standard Bake/Selected to Active/cage/normal, shader maps, Polypaint; CPU/CUDA/OptiX as supported | reference render/bake parity, ordinary Blender workflow preserved; no approximation of exact bake |
| Q9 | Performance A/B against same binary flags off/on and CLEAN/FIX02 where compatible: L3-L7, multi-layer, symmetry, brush, rebuild, subdivisions, 2K/4K/8K, UDIM | repeated cold/warm p50/p95, RSS peak, VRAM, allocations, stage timings, trace-off primary run |
| Q10 | Retrospective full audit ownership, integer overflow, cancellation, failure injection, regression compatibility and installation | source/test inventory, repeatable raw logs, explicit exceptions, rollback artifact |
| Q11 | Interactive artist stress session + clean reinstall and older project reopen | recorded native operation results, no crash/data corruption, manual UX checks |

## Execution order
1. Static CI and full native compile once on frozen candidate; stop on build failure.
2. Run small independent functional fixtures first, including deliberate failures, then large workloads. Never infer PASS from a process merely exiting successfully.
3. Compare original native/HQ results against same-binary isolated A/B; test candidates individually, cumulatively, and with interactions (layers+modifiers+animation+UDIM+Undo). Distinguish bitwise equality, numerical tolerance justified by algorithm, and visual/reference quality.
4. Escalate resolution within measured RAM/VRAM headroom on RTX 3080 10 GiB; report unrun cases as NOT RUN, not PASS. Performance measured without trace, diagnostic runs separately. At least five repeats for short stable benchmarks; longer cases repeat as practical, report sample counts.
5. Native UI/manual tests separate from background bpy; save/reopen checks and recovery after cancel/crash. No experimental feature promoted merely because standalone CI passed.
6. Only promote individually qualified optimization combinations to automatic default. Freeze promoted configuration and rerun full critical regression matrix. Keep failure logs and baseline artifacts. Never modify FIX02 to make comparisons pass.

Existing native kit: full_bse_animation_native.py; full_bse_bake_single_ab.py; recovered Normal/Vector TBN and coverage probes. Inventory remaining donor tests, add non-vacuous sculpt/displacement and native reconstruction fixtures, explicit UDIM tile readback verification, true large-resolution performance workload and fault-injection campaign before Q6/Q9. Physical brushes/deformation research excluded from release scope; port 5.4 independently qualified. This matrix is a release gate plan, not completed tests.

## Q2-FIX02 mandatory numerical gate
See FULL_BSE_FIX02_CONVERGENCE_GATE_20261212.md. Separate exact native replay and full-surface equivalence of original FIX02 and cumulative candidate before any FP32 promotion. Q6 fixture readback must distinguish real UDIM tiles; RNA active_index alone is insufficient. Run small 64px parity and 512px threshold cases first; 2K/4K/8K only within measured headroom. The staged pixel budget is not total RSS. Native test kit uses disposable tile removal after readback and native filled tile creation; no lossy export. 

## Q2-SEP — mandatory separation qualification
All three native Separate modes, both outputs and repeated splits; compare exact stable corner-to-grid provenance, independent modifier ownership, native MDisps and every layer at positive/negative/zero strength and visibility, L0 and HR. Include adjacent connected faces (new boundary), disconnected islands, material splits, previous Edit Mode changes, loose/empty subsets, shared mesh users, external displacement, procedural texture UV, animation/drivers, Mask, Polypaint and Face Sets. For corrected stacks, independently resolve High/Axis/Low records to each child and reconstruct complete surfaces including seams; never drop corrections or treat matching High bits as proof of unchanged response. Test invalid identities, stale High, degenerate frames, allocation/refusal and cancellation before mutation. Verify undo/redo and save/reopen with exact owner-specific payload receipts. A refusal of a corrected stack is a safety gate, not a PASS of Separate functionality. SEP03 native fixture is a first noncorrected nearest-vertex test only; full grid correspondence, corrected split transaction and native execution still required.
