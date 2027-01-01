# BSE master continuity audit — 2026-12-19

Purpose: recover existing work before new implementation. Documentation-only branch based on 9cb538916151f50f1bc98ca985ce2c40664fb042; not a release or integration baseline.

## Pinned evidence
- [General convergence and ownership audit](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/9cb538916151f50f1bc98ca985ce2c40664fb042/doc/sculpt_extended/FULL_BSE_CORRECTION_CONVERGENCE01_20261216.md)
- [Feature recovery and PORT54 audit](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/cf579abe7f820cc3d52ae67c71953861b9d145f0/doc/sculpt_extended/PORT54_SCULPT_MESH_REMESH_FEATURE_AUDIT_20261212.md)
- [STABLE01 RC2 convergence](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/61f75664c6f5a0e493cdeabbb27dc3dc2771c34d/doc/sculpt_extended/tests/STABLE01_RC2_CONVERGENCE_20261208.md)
- Historical inventory CI 48905122213: 136 references, zero reported errors according to PORT54 audit; artifact not independently inspected in this turn.

## Planned index (files pending unless present)
01_FEATURE_INVENTORY.md
02_NATIVE_CODE_MAP.md
03_ARCHITECTURE.md
04_CPU_PERFORMANCE.md
05_MEMORY_GPU.md
06_CORRECTNESS_UNDO.md
07_VALIDATION_BENCHMARKS.md
08_BRANCH_COMMIT_MAP.md
09_OPEN_ISSUES.md
10_PROJECT_RESUME.md

## Evidence rules
Record source ref, path, feature, domain, dependencies, activation, native build and test evidence separately. Distinguish designed, implemented, integrated, native-validated and default-enabled; unknown is not PASS. Reuse historical evidence only for matching source/configuration/fixture/assertions. Do not equate detached prototypes with production authority. Do not infer ordinary Mesh gains from CCG benchmarks.

## Scope
General BSE inventory includes experimental physics, deformation and EXTREME research. PORT54 is a separate migration scope: exclude experimental physics/deformation initially, preserve qualified Draw Transport, layer animation, ordinary Sculpt optimizations and guided remesh. No native changes or new native tests in this checkpoint.

## Next
Recover feature inventory from pinned audits, reconcile later BC2, symmetry, corrected subdivision and Undo branches, then verify actual source anchors and runtime evidence. Preserve existing mechanisms rather than duplicate them.

## Current checkpoint — 2026-12-20 (supersedes earlier resume order)
BUILD10 source pin 86b6f5c8fc13 unchanged. 08A–H first-pass source audit documented, not native release qualification. 08I01 ANG02 loose geometry batching absent; 08I02 ANG01A parent preparation absent; 08I03 ANG03 budget telemetry absent at inspected sites; 08I04 XPERF word clear default ON, replay/tile/hybrid diagnostic only. 08I05A historical normals recovery; [08I05B–H consolidated design](08I05B_H_EXTREME_DESIGN_CONSOLIDATION.md) commit 376eb36cddbc: hybrid normals N01–12, page store, PBVH, virtual layers, adaptive COW Undo, GPU residency, out-of-core. Design is not implementation; reuse existing C01–C05/E00–E08 and immutable store (05A11). Next 08I05I actual donor reconciliation; 08I06 standard sculpt; 08I07 RAM; 08I08 candidates; 08J dependencies; 09 open issues; 10 final donor decision; 11 port. User decision: finish audit before BUILD11 or port; freeze BUILD10 only after gates, BUILD11 minimal verified benefit or reproduced blocker, no automatic experimental promotion. Open AB02 continuation, corrected High/Axis/Low authority, structural history/recovery, RNA startup, native performance/8GiB qualification and upstream pin. No new native tests or functional edits. Initial port excludes experimental physical/deformation brushes; preserve qualified ordinary Sculpt, layers, symmetry, guided remesh, Draw Transport and animation. Instant preferred.

## Latest checkpoint — 2026-12-20, after AUDIT10A (supersedes prior next steps)
First-pass audit 01–09 complete. [08I05I](08I05I_EXTREME_DONOR_RECONCILIATION.md) 88bc34c47e5a; [08I06](08I06_STANDARD_SCULPT_HIGH_RES.md) eec810ef4d9a; [08I07](08I07_GLOBAL_RAM_ALLOCATION_LIFETIMES.md) 990c3a989318; [08I08](08I08_BUILD11_CANDIDATE_REGISTER.md) 6faf619b0e58; [08J](08J_CROSS_SUBSYSTEM_DEPENDENCIES.md) 6a1e1e2efb67; [09](09_OPEN_ISSUES_RELEASE_TRIAGE.md) 696c8d74bd1b; [10A qualification checkpoint](10A_FINAL_QUALIFICATION_CHECKPOINT.md). BUILD10 pin 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d provisional unchanged. Next Q00 retrieve exact binary/fixture hashes, startup and existing native reports, then Q01–Q08 targeted qualification. No cumulative PASS, no BUILD11 authorized, no port implementation. Preserve restrictions and user decision; no new functional edits or tests.

## Latest reconciliation — 2026-12-20
Verified live stable/opt-stable01 head 5e7786afbefce8b603fec7cc57ae5bb3e4c1264a is one commit ahead of tested source 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d, zero behind, only BUILD10_T02_A_SUBDIVISION_FINAL_20261220.md changed. Read that report directly; original ZIP not independently reread here. Tested executable SHA256 4f43482dba2a48403a34293878a9c6fba9533295b994210f56be40f205e6ad58. LionSculpt ten legacy layers: release L5/L6 medians 8.034/28.098s, all17 off 33.837/118.424s (~4.21x internal); peak working 3872.53/12580.38 MiB vs 4614.98/15332.38 MiB. 30/30 execution PASS, 538/672 exact overall, 528/528 with V06 enabled. A07 not exact; reference release R1, not stock or independent oracle. T02-A qualified for tested fixture/profile per report, not full T02/T03 release certification. Retain release profile, V06, Combined V05, all17 mechanisms, V03 topology/base phase off and base cache zero. No BUILD11 solely for subdivision. Q00 partially reconciled; next startup RNA/route receipts and remaining reports, Q01 Undo. Q06 reuse T02-A evidence, rerun only missing gates. No new native runs or functional edits. Port remains gated.


## 2026-12-22 — Developer handover extension
[10B latest evidence](10B_LATEST_EVIDENCE_RECONCILIATION.md): M05 C04 47 native unit tests + scale benchmark PASS, HIGH AB both INCOMPLETE; no production admission. [11 port continuity](11_PORT54_CONTINUITY.md) records live refs and M05-only scope freeze. [12 onboarding](12_DEVELOPER_ONBOARDING.md), [13 build/CI](13_BUILD_CI_REPRODUCIBILITY.md), [14 source navigation](14_SOURCE_NAVIGATION_AND_EXTENSION.md), [15 license/provenance](15_LICENSE_AND_PROVENANCE.md), [16 independent validation](16_INDEPENDENT_HANDOVER_VALIDATION.md) provide initial handover procedures and explicit gaps, not completed independent validation. Next: recover HIGH AB local reports, complete M05 under existing scope, full diff/call-site and license census, clean independent build and onboarding. No source edits, workflow changes or release certification.


## Full fork scope
[17 — Full fork coverage](17_FULL_FORK_COVERAGE.md) expands the audit to all modified subsystems, including Cycles/rendering and historical experiments. Census pending; M05 implementation freeze remains unchanged.

## Follow-up preservation audit (2026-12-22)
- 18A–D: subsystem routing, source probes, selected patches, ordered preservation register.
- 18E–H: bake callsites, operator authority, recovered contracts and deferred BAKEMASTER design.
- 19A–D: ownership, PBVH, draw route and Object Mode/GPU probes. Read alongside 08E01–05; not independent native qualification. Shared IBO local opt-in may be enabled by startup setdefault; verify installed activation, not local getenv alone.
- GPU vertex buffer unique-line probe (not ordered diff): [[{"line":198,"l":"  memcpy(verts->data<uchar>().data() + a->offset + size_t(v_idx) * format->stride, data, a->type.size());"},{"line":218,"l":"  memcpy(verts->data<uchar>().data() + size_t(v_idx) * format->stride, data, format->stride);"},{"line":233,"l":"    memcpy(verts->data<uchar>().data(), data, size_t(vertex_len) * a->type.size());"},{"line":238,"l":"      memcpy(verts->data<uchar>().data() + a->offset + size_t(v) * format->stride,"},{"line":239,"l":"             static_cast<const uchar *>(data) + size_t(v) * stride,"},{"line":259,"l":"  access->_data_end = access->data_init + size_t(verts->vertex_alloc) * format->stride;"},{"line":295,"l":"size_t GPU_vertbuf_get_memory_usage_size()"}],[{"line":198,"l":"  memcpy(verts->data<uchar>().data() + a->offset + v_idx * format->stride, data, a->type.size());"},{"line":218,"l":"  memcpy(verts->data<uchar>().data() + v_idx * format->stride, data, format->stride);"},{"line":233,"l":"    memcpy(verts->data<uchar>().data(), data, vertex_len * a->type.size());"},{"line":238,"l":"      memcpy(verts->data<uchar>().data() + a->offset + v * format->stride,"},{"line":239,"l":"             static_cast<const uchar *>(data) + v * stride,"},{"line":259,"l":"  access->_data_end = access->data_init + size_t(verts->vertex_alloc * format->stride);"}]].
- Four inspected Object Mode/GPU files identical across donor and migration; this does not establish full viewport parity. Remaining: full ancestry, actual native benchmark recovery, GPU backend lifetime and eviction, tags enumeration, current branch reconciliation.

## Expanded preservation evidence — 2026-12-22
19A–H ownership, viewport, GPU, core, DNA/RNA and Undo; 20A–B Sculpt/topology/animation/data; 20C–D Cycles core native source differences; 20E_CROSS_SUBSYSTEM_PRESERVATION.md dependency order and qualification limits. Cycles design-only experiment does not imply donor core is unmodified. Native evidence and full ancestry remain open.

## Handover checkpoint 21
Read 21_AUDIT_HANDOVER_CLOSURE.md before resuming. Documentary baseline consolidated; full technical audit and native qualification remain open.


## 2027-01-01 — ARCHIVE01-FINAL-A22 master navigation
This section supersedes earlier navigation order, not historical qualification or scope restrictions. Audit branch is documentation-only.

- [10_PROJECT_RESUME.md](10_PROJECT_RESUME.md) — verified blob `44a7bd1babdfd6d0405a591e7e9574bd95d6d391`
- [03_ARCHITECTURE.md](03_ARCHITECTURE.md) — verified blob `9f90fcce61d5521bacb135314038bbdbed215130`
- [02_NATIVE_CODE_MAP.md](02_NATIVE_CODE_MAP.md) — verified blob `a593078abdc630d5a27a1129c327ff82d20c93f8`
- [08I08_BUILD11_CANDIDATE_REGISTER.md](08I08_BUILD11_CANDIDATE_REGISTER.md) — verified blob `b7bd5384ef93766b9b3e2c08dbb2223d2f1ec80c`
- [BSE_OPTIMIZATION_MATRIX.json](BSE_OPTIMIZATION_MATRIX.json) — verified blob `2075ab8592173f18888f21296eb1721cf96a79e4`
- [BSE_BENCHMARK_CATALOG.json](BSE_BENCHMARK_CATALOG.json) — verified blob `b8bc95c005b046cbe102a4af657748dc1ea02f5f`
- [BSE_REGRESSION_CATALOG.json](BSE_REGRESSION_CATALOG.json) — verified blob `372ecd04fd37a3eb4d53982d8b992e30ed1ef8ef`
- [BSE_DEPENDENCY_MANIFEST.json](BSE_DEPENDENCY_MANIFEST.json) — verified blob `7221ee37676ce2899e9c9a9fa61c0e50448a7262`
- [BSE_ARCHIVE_MANIFEST.json](BSE_ARCHIVE_MANIFEST.json) — verified blob `2a9183b613d7594b33abef798f5baedaaa91e099`
- [13_BUILD_CI_REPRODUCIBILITY.md](13_BUILD_CI_REPRODUCIBILITY.md) — verified blob `5266d6e1e209436365fe59a0343ec3f66fd4d5b1`
- [16_INDEPENDENT_HANDOVER_VALIDATION.md](16_INDEPENDENT_HANDOVER_VALIDATION.md) — verified blob `9734a3cd1a0c2c4f931d64f9ed31bf26896f5c71`
- [11_PORT54_CONTINUITY.md](11_PORT54_CONTINUITY.md) — verified blob `6a3f377f1a19a9238e7dcb1d1ccc5263ae8ecf3e`
- [21_AUDIT_HANDOVER_CLOSURE.md](21_AUDIT_HANDOVER_CLOSURE.md) — verified blob `35d364ac02411ae211c85afc49edced9b561d55b`

### Future roadmap (proposed, not implementation authorization)
1. A23 reconcile missing evidence and manifest document identities; classify gaps and archive access.
2. Recover original receipts, FIX16/FIX17 and TITAN qualification mapping; reconcile BUILD10 binary identities, complete optimization schema and exact source/function/flag mapping.
3. Verify current archive/LFS/dependency integrity and permanent storage; no deletion or bulk recovery without approval.
4. Independent restore and clean build under explicit authorization, with T01–T08 and targeted native gates.
5. Resume M05/HIGH ownership only under approved scope; resolve open correctness and lifetime gates before production admission.
6. Select BUILD11 or future port donor explicitly; preserve TITAN/BUILD10 and negative experiments; follow port P0–P8. No merge or automatic promotion.

Status PARTIAL / NOT CERTIFIED. No new native execution.
