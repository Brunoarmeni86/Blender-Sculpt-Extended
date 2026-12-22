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
