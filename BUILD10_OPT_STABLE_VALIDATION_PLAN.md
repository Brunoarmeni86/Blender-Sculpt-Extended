# BUILD10-OPT-STABLE — Build and cumulative validation

Date: 2026-12-19. Base source BUILD09 f999dfee3775; consolidation register commit 32c69ee833c58256b1a0b3932380c809461a23ef. Branch stable/opt-stable01. Preserve all 331 post-BC1 commits. No rollback.

## Phase 0 — Freeze
Preserve existing operational defaults, explicit user overrides, safety gates and fallback paths. Preserve BC1 V01–V10 mechanisms, sparse layers, PBVH/CCG, Undo compression/raw fallback and integrity corrections, Mask/Face Sets/Polypaint, Shape Key, Draw Transport and symmetry corrections. Keep Strength Reconstruction. Do not promote ABS01 authority, experimental Global Frame, RC2 rehearsal or unqualified BC2 brush flags. Resolve TOPOLOGY_V03 and BASE_PHASE_V03 startup precedence against historical runner before changing them; retain existing values if evidence is insufficient. Record exact effective flags and source hash. See BUILD10_OPT_STABLE_REGISTER.md.

## Cumulative validation matrix
| Gate | Workload | Acceptance |
|---|---|---|
| T01 | Clean Windows native build/install | Build succeeds; executable hash, source commit, configuration and installed scripts recorded |
| T02 | Effective startup profile | Record actual flags and native route receipts, dependencies and fallbacks; explicit overrides respected |
| T03 | Multires subdivision L4–L6 | Identical fixture and topology; compare coordinate/normal arrays against BUILD09; retain V06 repeatability; investigate any new residual |
| T04 | Sculpt Layers strength/visibility and commit | Compare final surfaces, protected payloads, ownership and seams; no cumulative drift regression |
| T05 | Sculpt and MemFile Undo/Redo | Round-trip geometry/channels/metadata, raw and compressed paths, redo invalidation and failure handling |
| T06 | Mask, Hidden, Face Sets, Polypaint | Native operations and undo parity; preserve unaffected channels |
| T07 | Performance and memory | Same fixture, hardware and workload; operator and wall time separately, peak working/private bytes, minimum free RAM; record anomalies and route evidence |
| T08 | Save/reopen | Compare persistent payloads, identity, geometry and channels; source fixture unchanged |

## Execution protocol
Windows 11, RTX 3080 10 GiB, approximately 32 GiB RAM. Use fresh processes, fixed fixture hashes and matched BUILD09 control. Reuse historical evidence rather than repeating every isolated campaign. Start small and scale to L6 only after correctness and resource preflight. L7 not required. Do not remove resource safeguards. Report raw timings and repeated medians where feasible; do not equate operator speedup with end-to-end speedup. Any failure blocks promotion of the affected route; preserve reports and investigate before changing defaults.

## Handoff
After T01–T08, publish source/executable hashes, effective profile, native reports, PASS/FAIL per gate and unresolved deviations. BUILD10 becomes the reference for later ABS01 authority work only after cumulative acceptance. Current status: plan published; no new C++ changes, compilation or native tests performed in this phase. V03 precedence remains unresolved.
