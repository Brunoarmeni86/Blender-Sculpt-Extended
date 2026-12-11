# STABLE01 — Stabilization and release contract

Status: OPEN / native validation pending.
Frozen starting point: 6398ac6662bf12a5a6c0bf5a0883ad984cbee6fe
Source branch: audit/t1539-recovery-screening.
F22-J1 standalone CI: run 47893810244, success.
This is not a release or a production-authorization decision.

## Active convergence roadmap (2026-12-10)
Read [STABLE01_CLEAN_BUILD_XPERF_ROADMAP.md](STABLE01_CLEAN_BUILD_XPERF_ROADMAP.md) before every checkpoint. The agreed target includes recovery and cumulative requalification of previously validated ordinary XPERF optimizations, not unqualified EXTREME research. This supplements, not weakens, the release gates below. Record any exclusion explicitly.

## Scope freeze
Finish existing optimizations before expanding their architecture. Keep XPERF
experiments available on their own development track; no live provider or
dense-storage retirement in the stable defaults without native certification.
Do not globally enable diagnostic environment flags. No new persistent format
or numerical tolerance relaxation as a shortcut. Keep conservative fallback
and original-owner/channel semantics. No destructive changes to old builds
or projects. Use copies for legacy validation.

## A–G work packages and promotion gates
| Work package | Deliverable | Exit gate |
|---|---|---|
| A Freeze and inventory | Pin source, binary and baseline; inventory controls, default routes and dependencies | Reproducible clean build, F22 evidence collected |
| B Geometry | Resolve live/master roundtrip, protected fallback, closure and seam behavior | Exact protected and persistence contracts; verified candidate and fallback |
| C Lifecycle | Level transitions, Undo/Redo, load/save, Shape Keys, modifier/evaluator replacement | All required transitions and independent channels verified |
| D Multichannel | Layers, Mask, Polypaint, Face Sets, Visibility, mixed operations | No unintended changes, loss, aliasing or descriptor downgrade |
| E Performance | Matched native baseline and candidate measurements, CPU/GPU/memory | Complete effective strokes, p50/p95, peak RAM/VRAM, regression review |
| F Legacy | Open/edit/save/reopen representative previous projects | No data loss; legacy fallback and performance reviewed |
| G RC | Stable defaults and sustained mixed-workload test | All mandatory gates satisfied, clean CI/native builds; at least 1000 mixed effective strokes without crash |

A/B/C classification is provisional:
- A candidates: verified OpenSubdiv asset reuse, bounded allocations,
  already validated parallel paths, sparse implicit-zero retention after C02
  native A/B and signed-zero/descriptor checks.
- B priority: regional layer publication, CCG retention and deferred sync,
  level changes, PBVH/GPU updates, channel independence and legacy fallback.
- C: persistent normal cache, native writer closure, actual read pin,
  virtualized normals/coordinates. Shadow remains non-authoritative.
  Do not block a useful stable release on the 300M research target.

## First native campaign
Compile once from the exact clean candidate on the existing VS2022 build tree,
install to a fresh directory, check executable build hash and SHA256,
run run_perf06_f20_campaign.py --suite f22 --repeats 11 --timeout 1800.
14 groups: eight equal-level ordinary/protected L4 combinations of KEEP_CCG
and DEFER_SYNC (C02 on), six L5–L7 fixed/offset verified timing groups.
Retain all reports including failures; do not infer acceptance from exit code.
Record raw forward inverse evidence, protected old/live/new comparisons,
shadow exact/retry/fallback, cache bytes, refresh route, persistent channels,
identity and complete timing. Missing evidence is a blocker, not a pass.
F21 partial timings are not release benchmarks. Preserve the existing
reference and exact bitwise checks; distinguish numerical acceptance from
evidence completeness and execution status.

## Release benchmark plan
Use same fixture, executable/configuration identity, machine, brush and path
when comparing baseline vs candidate. Report stroke/commit/depsgraph/PBVH/GPU
separately where instrumentation exists; distinguish warm/cold and measured
vs theoretical. Compare release defaults, not only opt-in diagnostics.
Workloads: 1M/10M/25M/50M samples, 1/3/5/10 layers, L3–L9 where feasible;
sparse and dense Mask/Polypaint, mixed channels, Undo/Redo and legacy files.
100M–300M is experimental and resource-dependent, not a release prerequisite.
Set explicit regression budgets after collecting baseline distributions.
Never claim end-to-end speedup or resource savings from a microbenchmark.

## Current blockers
- F21 persistence: STAGED KEEP roundtrip 43 ordinary / 34 protected samples;
  rebuilding moves discrepancies into commit rather than proving parity.
- GLOBAL/REJECT protected coordinate changes: 2 samples observed in F21.
- Verified timing fixed stroke at index 10 failed; offset is a different
  workload, not a retry or equivalent benchmark.
- F22 diagnostics and standalone tests do not constitute MSVC compilation,
  native writer closure, allocation pinning or production cache admission.
- Stable default flag inventory and complete legacy/native campaign pending.

## Change discipline
For each promotion document source SHA, feature flag/default, eligibility,
fallback, tests, result archive, channel invariants and regression status.
Do not cherry-pick unrelated XPERF features into STABLE01. Review cumulative
diff before building, do not overwrite a validated installation, preserve
native reports even on failures. A release candidate requires a separate
explicit decision after the gates above.

### A1 prebuild review
Guard F22-F1 protected payload observation with independent descriptor extent
and allocation size checks for old and candidate grids. On refusal retain
legacy transaction semantics, report incomplete evidence. Add positive and
negative synthetic completeness tests; a mismatch/fallback may be complete
evidence but never numerical acceptance. No native solver or defaults changed.

### CI branch coverage
STABLE01 uses the existing T1539 sparse prewrite shadow checks workflow;
only the push branch selector is extended. Passing standalone CI is a
prebuild gate, not a native release certificate.

### A3 flag/default audit
The local commit toggle defaults on but AUDIT04 layer routing supplies false
for native authorization. STAGED A/B sets both legacy control and staged
publication; ordinary execution does not gain that benchmark route by
default. KEEP_CCG and DEFER_SYNC default on but depend on certified
publication and eligibility. Compact staging and exact journals are guarded
defaults, not independent authority. C02, frame cache, automatic batching,
normal scratch rows/grain remain opt-in. F22 observation controls are
diagnostic only. Do not set test-control or fault flags in release defaults.
The existing F22 matrix remains opt-in evidence, not a default-route
performance test. Next add a separate clean-environment native control
before any promotion.
stable01_flag_inventory.py records literal environment readers from all
source/blender C/C++ files, source SHA, and 29 manually reviewed baseline
controls; unreviewed names explicitly unknown. This is a lexical census,
not macro/alias analysis or runtime reachability, and anchor presence does
not prove unchanged policy. CI exports STABLE01_FLAGS and checks reviewed
anchors; no defaults changed in A3.

### A4 native profile separation
The existing F22 matrix remains the EXPERIMENTAL lane (14 groups).
New --suite stable01 has 12 same-binary GLOBAL cells: L4/3 layers and
L5–L7/1 layer, each with matched offset Draw workloads under LEGACY
(refresh-off control, not a historical binary), DEFAULT (no operational
BLENDER overrides), OPTIMIZED (C02 only, not a promoted default).
CHECK may set trace/surface-audit flags; TIMING retains only profile
overrides and harness variables, verifies every effective stroke outside
timers. The existing runner's route check still requires GLOBAL; if a
future default changes route, explicitly update the expected-route
contract before using this baseline. L4 uses numeric reconstruction
and reopen; L5–L7 do not certify persistence. Profile identity and
actual flag records must match; failed strokes and partial timings
are not accepted. --suite stable01-all combines the 12 cells and F22's
14 experimental cells in one campaign without changing runtime defaults.
No historical binary or clean-end-to-end UI FPS measurement yet.

### A5 prebuild refresh comparator correction
Native sculpt_ops.cc emits SYNC_ONLY when KEEP_CCG is admitted and DEFER_SYNC
is off. Mixed controls must record that legal route rather than classify it
as missing execution. Fixed 00/11 controls retain exact expected sequences;
NO_PENDING can only be removed at the known protected setup boundary.
This is observation only, not a proof of numerical or lifecycle acceptance.

### Parallel work while A5 native compilation is running
Freeze stable/stable01 at A5 e5dd279c41d2d2f93c95365754392c7e75179b95; prepare separate
stable/stable01-next without changing the running checkout or executable.
Offline review uses relocated cell directories rather than original Windows
paths. Compare identity, profile, timing completion and effective strokes,
initial and per-stroke visible/channel hashes before reporting paired ratios.
Layer payload hashes can differ under C02 and are not silently accepted as
persistent equivalence. Numeric acceptance remains separate. No runtime
changes or promotion before native evidence. Review tool runs without bpy.

### B1a shared C02 sample equivalence predicate
Factor the existing finite-prefix/bitwise comparison into the existing
layer-stage header and exercise it using the same native C02 call site.
Retain the cheap early nonzero/signed-zero rejection and actual native
vector arithmetic. Test positive/negative strength with signed zeros,
subnormal nonzero payload, nonfinite prefix/output and late incompatible
sample. No default promotion, no compaction of allocated grids, no change
of descriptor or publication policy. Native A5 binary remains frozen.

### B2a bounded representable-float solver witness
Extract the existing F22 adjacent search into a shared helper; preserve its
26-neighbor traversal and native exact forward replay callback. Reject
nonfinite centers/probes. Tests cover exact hit, exhausted finite search,
center exclusion, max-float and cancellation. A missed search proves only
that this bounded set did not contain a matching candidate. No candidate
is installed and no tolerance is introduced. B2 final solver choice still
requires F22 forward and independent canonical/roundtrip observations.

### B3 planned fallback protection admission
Do not infer a full unchanged footprint from Mask or Hide alone. First
compare original canonical, edited live and reconstructed canonical positions
on the exact same protected slots; distinguish preexisting live changes
from publication changes. Require owner/layout, clean channel state, complete
writer and seam closure and independent reconstruction before preserving any
old payload in a changed grid. Do not copy protected positions back into the
live CCG after commit as a substitute for master correctness. Refuse an
unproved local candidate before stores; keep the A5 conservative fallback
unchanged until evidence identifies an admissible correction.

### B3a protected slot transition classification
The existing bounded F22 global diagnostic now classifies all protected
slots into unchanged, before-publication, publication-only, restored,
all-distinct or invalid. Add bounded per-slot records and boundary/interior
counts without changing old F22 aggregates or persistent state. Invalid
patterns and nonfinite inputs cannot certify protection. Standalone tests
cover all eight equality patterns and nonfinite input. No solver promotion.

### B4 local route admission review
The current native call passes false as layer authorization; the explicit
legacy test control and scope do not grant production admission. Existing
PERF02 source contract tests already guard pre-store preparation, refusal,
unknown writer revocation and separation from the native base permit.
Do not add another independent authority system or replace false with a
coverage observation. A future admitted route must bind original owner,
view, layout and active layer, close all writers and seam dependencies,
validate candidate before stores, and independently reconstruct persistent
geometry. Until native evidence, keep this existing guard unchanged.

### B5a refresh observation
Explicit commit currently keys the no-pending decision on coordinates, not
Mask/Hide. Capture these two dirty flags before commit and report them
with the actual tag/defer decision under existing trace control. This is
not evidence of a Mask/Hide bug by itself: independent channel publication
may already synchronize correctly. Preserve the existing refresh policy
and F22 marker. The trace has no authority; source test checks order and
absence of additional tag/retention writes. B3 observation now additionally
checks grid side/area and detached reference dimensions before indexing.

### C1/C3/C4a existing limit cache consolidation
S02 already retains shared topology and prepared CPU assets, not live
numeric/displacement evaluators. S08 already caches bounded raw interior
limit samples across nested levels. Do not duplicate these architectures.
Share the existing dyadic mapping with standalone up/down tests, guard
negative indices/layout/actual sample extent, and exclude boundary slots.
Release the local reference to rejected/disabled prior cache before full
CCG evaluation; admitted source remains alive through the existing build
scope. Other shared owners are not forcibly retired. No default change;
8 MiB destination payload budget is not a simultaneous RSS limit.
C2 already has bounded regional face batching, auto tuning and S04 tiles;
oversized singleton remains a known exception when tiling is unavailable.
C5 already has opt-in 32 MiB logical chunked CPU draw staging; indivisible
oversized nodes and backend/GPU allocations are outside this nominal cap.
Native parity, actual peak memory and GPU completion timing remain open.

### C2/C5a bounded tuning and draw capacity census
Regional autotuning now distinguishes the effective batch cap and native
derivative mode. Bound per-thread state to 64 keys, clearing old tuning
history on a new-key overflow; no evaluator or geometry changes. C5 adds
64-bit full-display per-node counts before index/VBO construction in the
existing opt-in draw profiling lane. Test signed offset and uint32 index
count domains, including a CCG that fits globally but a hypothetical single
node does not. This is a conservative risk census, not a runtime draw refusal
or node splitting fix. Hidden/coarse display can reduce emitted indices.
The current oversized singleton batch and indivisible PBVH node remain
explicit limitations. No new default flags enabled.

### C5b experimental whole-face PBVH budget
Add opt-in BLENDER_MULTIRES_PBVH_GRID_BUDGET_STABLE01=1, combining the
existing face threshold with actual coarse-face corner counts and a
conservative 32 MiB logical flat-layout vertex staging target (32 bytes per
vertex estimate). Preserve native partition by default, refuse regrouping
mixed sharp/smooth meshes, never split a coarse face, guarantee nonempty
spatial partitions for the candidate, preserve material splits. Single-face
and depth-limit exceptions are reported rather than silently dropping data.
No guarantee of GPU residency, index representability for indivisible faces,
or unchanged brush/Undo behavior across partitions. Native A/B must compare
coverage, channels, bounds, PBVH and draw buffers before promotion.

## STABLE01 stabilization objective — cumulative audit decision

Priority: deliver a genuinely usable stable build with the already
implemented optimizations admitted by default where independently proven.
Freeze architectural expansion; XPERF/300M, live normal virtualization and
new PBVH subdivision designs are deferred until the release gates pass.
A5 remains frozen at e5dd279c41d2d2f93c95365754392c7e75179b95; NEXT audit
baseline is 3108f12ff71cbe3300faf7471a10a6f62d7840d0 (standalone CI 46/46).
The following backlog is ordered by dependency, not feature count:

| ID | Work | Gate |
|---|---|---|
| S06/S07 | Common initial fixture and offline raw-evidence review | Reproducible comparable profiles; missing evidence fails closed |
| S02/S03 | Numerical reconstruction and protected fallback | Exact protected/persistence contracts; no tolerance relaxation |
| S01 | Regional publication admission | Complete writer/seam closure, original owner/layout, independent reconstruction, transactional refusal |
| S04 | Effective native timing | All requested strokes verified; no partial benchmark promotion |
| S05 | Retained view and channel lifecycle | Undo/Redo, levels, save/reopen, Mask/Hide and other masters consistent |
| S08/S09 | Existing CCG/PBVH/batch optimization review | Demonstrated benefit; bounded scratch or explicit exceptions; no redundant redesign |
| S10 | GPU and legacy validation | Actual native interactive measurements and representative old project roundtrips |

RC0: geometry and regional admission. RC1: cumulative optimization and
multichannel lifecycle. RC2: legacy, sustained mixed workloads and GPU.
These are proposed validation milestones, not guaranteed build counts.
Do not treat standalone CI, diagnostic observations, or theoretical memory
savings as native certification. No default changes until the relevant
promotion gate passes. Reassess on A5 archive arrival; never modify the
running source or overwrite its executable. Work on NEXT may address
confirmed harness/source flaws independently of the ongoing campaign.

### AUDIT-S06 common-fixture correction
NEXT prepares one neutral LEGACY fixture per level (no BLENDER operational
profile overrides in PREPARE), then DEFAULT and OPTIMIZED copy that exact
factory .blend only after matching source, executable, scripts, workload,
successful preparation, neutral flags and SHA256. No silent independent
preparation if origin is absent in the cumulative campaign. Reused preparation
is explicitly recorded, not represented as a new invocation. A5 archives
predate this policy and remain evidence but not shared-fixture certification.
Native defaults and the frozen A5 branch are unchanged.

### AUDIT-S07 raw-evidence review
Offline review recomputes warm timing metrics from native rows, rejects
nonfinite/negative/inconsistent totals, checks native/requested path and
step count, cross-checks results and campaign summaries, reparses CHECK
route/protected persistent hashes using the existing parser, and independently
reads actual CHECK/TIMING/REOPEN operational flag files. Verify factory
file SHA256 and neutral shared origin via relocated directories. A5 can
still be examined as independent-fixture observations, not shared-fixture
performance certification. TIMING visibility is only a hidden count; exact
spatial visibility and payload parity remain separate release gates. No
promotion authority and no runtime changes.

### AUDIT-S02a independent pre-publication candidate observation
Reuse the full native detached reference evaluator before the first active
layer store, with private replacement pages, copied active directory and
ordered shallow stack nodes (borrowed immutable payload only). Never swap
live pointers to create the preview. Compare full edited live target,
original unchanged slots, and original protected slots; count boundary and
interior mismatches separately. Keep the existing equal-level bounded scope,
16-layer cap and 64 MiB numeric payload budget (not RSS); refuse missing or
nonfinite evidence. Only CHECK canonical lane enables the new probe; timing
and production defaults unchanged. No promotion or candidate substitution.
Native compilation and exact replay remain mandatory. A mismatch in this
probe can locate the persistent divergence before publication, not authorize
a different payload or assert writer closure.

### AUDIT-S02b first-exact candidate A/B on detached pages
Retain at most 128 strict-interior local forward witnesses per commit, in
deterministic order reverse, double legacy, double ordered, adjacent float.
Exclude fully masked/hidden or invalid-mask samples from correction selection.
Preserve the original F22 diagnostic comparisons and stage. Reuse private
S02a pages after the original evaluator has been destroyed, evaluate the
corrected variant independently, and record both whole-surface results and
candidate counts. No candidate installs to persistent storage. Boundary
closure and actual writer admission remain separate. A local exact hit is
not proof of an independent exact reconstruction, and a bounded miss does
not prove impossibility. A5 native archive still pending.

### AUDIT-S03a exact scratch repair candidate
A5 F22 established protected old/live exact but old/new divergence in the
global fallback. S03 restores protected old payloads in isolated scratch
only after confirming old/live equality, bounded scope and valid descriptors.
Rebuild original fallback candidate (including actual C02 omissions) and
repaired candidate independently with the existing ordered stack evaluator.
Require exact old coordinates at EVERY protected slot and exact baseline
coordinates at EVERY other slot. Roll back all scratch stores on refusal or
allocation failure; normal global transaction owns publication. No regional
authority or tolerance. Max 4096 corrections, 64 MiB numeric estimate.
Opt-in --stable-protected-repair, separate --suite stable01-repair, protected
C02 CHECK GLOBAL/REJECT only, no timing activation. Refusal leaves legacy
behavior (including known protection defect), not a certification; native
results are required before promotion. No guarantee of other channels or
lower-level/mixed/procedural scope. Frozen A5 remains unchanged.

### AUDIT-S02d anchored incremental displacement alternative
A5 local inversion candidates overlap and cannot explain all misses. Compare
an independent third private-page variant driven by actual whole-reference
misses rather than the local witness. Use previous persistent active payload
plus inverse local tangent applied to double(target - old independent
canonical position), divided by strength. Preserve unchanged float bits.
Bound to 128 selected strict-interior slots, reject changed protected slots,
nonfinite and ill-conditioned arithmetic; restore original stage before this
A/B, never combine S02b with it silently. Compare whole-surface reconstruction
again. Local tangent is still only an approximation to rounded native stack
and seam coupling; no publish authority or default changes. Actual native
improvement remains unmeasured. S03a remains an independent scratch candidate.

### AUDIT-S02e bounded iterative native residual correction
S02d CI passed. Add a separate private-page A/B initialized from the original
stage, not from either earlier corrected variant. Up to three iterations,
128 selected strict-interior slots, only unprotected valid masks. Invert
actual independent reconstruction residual, add to current private payload,
rebuild with existing independent evaluator. Accept a trial only if at
least one slot strictly improves and every other slot is bit-identical;
per-slot improvement prioritizes exact bits, otherwise strictly lower squared
error. Exact slots cannot regress, equal-distance changed encodings refused,
nonfinite refused. Roll back entire trial on any regression or exception.
Explicit extra retained full positions array within nominal 64 MiB numeric
budget. No tolerance for release acceptance, no persistent stores, no timing
lane or default change. Limitations: a single rejected member rolls back a
batch, rounded no-op stalls, no seam correction or exhaustive search.

### AUDIT-S02f prebuild cutoff
S02e standalone CI passed (47921465807). If a nonzero Newton displacement
rounds to the same float bits, try one representable step on the axis with
the largest correction/ULP ratio. No nudge of a zero residual; finite only.
This is a directed proposal, not an exhaustive search. If the full batch
fails, retry two disjoint halves against the last accepted complete view,
with rollback and the same exact per-slot gate. At most three iterations and
nine trial rebuilds; no recursive partitioning. Private pages only.
New focused --suite stable01-rc0-probe: ordinary KEEP, protected KEEP,
protected KEEP with S03 repair. Three groups, not full release campaign.
Freeze further solver expansion until native MSVC compilation and this
focused diagnostic campaign. Seam solving, actual authority and default
promotion remain open; the next build is an evidence build, not RC0 release.

### RC0 probe prebuild screening
S02f standalone CI 47922178813 passed. Use brace initialization for the
float3 candidate to eliminate ambiguous C++ declaration parsing; explicit
int64_t conversion in PBVH max calculation. Focused runner checks presence
and consistency of independent preview, correction and iteration records,
and both GLOBAL/REJECT repair evidence when requested. Missing or malformed
records do not count as complete. Evidence completeness is not numerical
acceptance, and standalone CI does not compile native Blender translation
units. Freeze after this prebuild review; retain logs even for exit 2.

### RC0 probe native build correction
Original archive T12_Build_20261207_222643_347, pinned dad31c6218b4:
CMake configure passed; native INSTALL failed exit 1. MSVC C2280 at
multires.cc:3755: deleted MultiresModifierData copy constructor. DNA's
explicit dna::shallow_copy is the intended non-owning descriptor copy API.
Correct both S02 preview and S03 repair sites (second site proactively).
No ownership transfer, no modifier-free call, candidate list uses private
stack nodes and evaluator lifetime remains nested inside borrowed storage.
Add source contract regression check. Native compile is still required;
standalone CI does not establish native translation-unit validity.

### AUDIT-S02g native-feedback filtered salvage
RC0 native feedback showed rejected mixed batches with individually improved
slots. Reuse S02e/f full trial and capture per-proposed-slot improvement.
Rollback original trial, compact only improving payload proposals, replay
filtered set independently with existing per-slot monotonic gate. If that
still fails, retry disjoint halves of the filtered set. Max four trial
rebuilds per iteration, three iterations; never accept output witnesses
without a fresh independent replay. No production publication. S02g
reuses existing independent oracle, ordered private descriptors, bounded
stage and exact rollback. Seam dependency closure is separate.

### AUDIT-S02c.1 reuse native seam dependencies
Census actual independent boundary misses (up to 128) using existing six
stage native seam lookup and reverse Plan. Expose sorted complete raw
members, then conservatively expand coarse-face perimeters for raw
displacement cross-grid dependencies and use existing forward closure.
Count potentially affected outputs, slots outside stage selection and
protected outputs. Mark truncated targets PARTIAL and invalid index or
budget INCONCLUSIVE. This is not a minimal inverse system and neither
selection nor output closure proves permitted payload writes. No seam
payload modification, no new persistent topology, no release authority.

### AUDIT-S02c.2-c.4 bounded coupled seam trial
The six-stage reverse read set and conservative forward impact set remain
separate from write eligibility. Only an owned private page, exact stage
selection, finite unmasked/non-hidden sample can be proposed. Up to two
raw samples (six scalar probes) and 128 targets; no persistent topology or
master writes. Use the actual rounded float probe increment and independent
native full reconstruction to capture cross-grid displacement reads and
stitching; reject any observed probe impact outside the conservative closure.
Damped scaled normal equations propose a trust-bounded step, not a proof.
Fresh independent reconstruction checks every output: protected/excluded/
out-of-impact outputs must remain bit-identical, and admitted outputs may
only improve or stay unchanged. Always restore detached pages, even if the
trial improves. Skip incomplete target census, excessive memory or >262144
positions. Native execution and combination with interior routes remain
pending; standalone tests do not certify the native translation unit.

### AUDIT-S02c.5 / S02h.1 constrained and composed private trial
Select a deterministic seed and its native reverse dependency group rather
than the first two unrelated global raw slots. This is not yet a complete
connected-component partition (coarse-face displacement coupling remains).
Measure responses of fixed outputs (protected/excluded or already exact)
and construct a deterministic bounded nullspace from up to 128 changed
fixed outputs. Project the damped solution into that space; a full-rank
constraint system is refused. The global independent float gate remains
mandatory. Store at most two accepted seam proposals as value copies;
replay only after an accepted interior iteration and exact original-payload
match. Compare every output against the interior reference, and protected
outputs against the original pre-edit view. Always rollback the seam replay.
No publication, no persistent topology, no evaluator reuse claim.

### AUDIT-S02j recovery of the original shared environment
The original A–G release contract remains the project authority: one stable
build, guarded optimized defaults, geometry/lifecycle/multichannel/legacy
and matched native performance. The seam solver is only a geometry gate.
Do not fork a new Multires runtime or promote XPERF research by association.
Reuse the PERF06 raw slot mapping in both canonical and private regional
queries. With the existing retained-assets diagnostic flag only, build a
bounded six-stage replay over <=4096 impact outputs and <=16384 raw slots.
Retain immutable CPU topology/prepared assets from the disposable baseline;
initialize fresh numeric and displacement bindings for every perturbation.
Require bitwise regional baseline parity against independent full CCG before
using regional probes. Fall back to the full probe route on failed preparation
or query; never reuse a displacement evaluator across writes. Regional probes
cannot observe out-of-domain effects: the fresh final global gate is mandatory
and rejects all observed excluded/protected changes. No production authority.
Count regional/full probes independently. Correct baseline retained payload
accounting to include old positions and baseline positions plus normals;
this is not a total RSS cap. The RC1 recovery A/B is diagnostic only.

### AUDIT-S02k shared frame and bounded adaptive response
Prioritize the largest residual (deterministic slot tie-break), then derive
actual-writer coarse-face and six-stage closure with the same helper as the
census. Regional response first perturbation has an independent complete
CCG parity and escape check; on mismatch use full queries. All final trials
still use the independent global gate. Reuse Jacobian for up to three
trust steps (1, 1/2, 1/4) without persisting payloads. Preserve zero-component
bits. Use the existing leased ready Commit Frame Cache inverse rows as a
proposal route; otherwise cache exact tangent columns only inside the
review, shared between anchored and iterative proposals. The inverse-row
float arithmetic is not claimed equivalent to Cramer in all cases. Both
remain diagnostics; protection and monotonic acceptance remain mandatory.
No second persistent frame cache, no default change, no measured speedup.

### AUDIT-S02l shared infrastructure exercise matrix
RC1 recovery now crosses full/regional perturbations with direct/shared
frame proposals for ordinary and protected fixtures (8 cells). The frame
option deliberately enables the existing fast tangent and frame-cache
controls only in STAGED CHECK, not TIMING or stable defaults. Therefore
this factorial experiment compares two paired proposal environments, not
an isolated measurement of cache speedup. Read actual shared/local frame
hits and regional/full query counts; a requested feature is not proof of
exercise. No new runtime environment flag.

### Consolidation ledger — one stable environment, not one algorithm
Use the existing owner registry, writer scope, sparse prewrite journal and
mutation coordinator as the transaction/lifetime authority; keep the
canonical publication receipt and region closure as proof and refresh
boundaries. Layers use their existing stage and C02 payload paths; Mask
retains its own address/level contract, fine delta and undo resample;
Polypaint keeps prepared/L0 routes; Face Sets retain subdivision mapping
and shared edit/visibility contracts. Recovery-stage, categorical image,
immutable page store and recovery observation bridge are candidates for
shared cross-channel recovery, not automatically production-authoritative.
XPERF normal band/tile/hybrid/cache/provider remain separate gated
representations until native writer/read-pin/consumer coverage is proven.
The next integration audit must record each component's actual callers,
ownership, feature gate, fallback, cross-channel invariants and native
measurement before promotion. Preserve independent global certification,
legacy files and the original A–G release gates. This ledger is a work
map, not evidence that every listed path is live or certified.

### AUDIT-S02m bounded distinct writer-group recovery
Try up to three distinct deterministic write subsets, each <=2 raw
samples. Equivalent seam targets sharing the same admitted subset do not
consume a second trial. Retry only degeneracy, quantized zero or rejected
numerical trial; stop on layout, coverage, ownership or evaluator failure.
Every trial restores its detached payload before the next. At most one
accepted group is retained for composition; no independence or parallelism
claim. Worst-case perturbation and final trial work rises up to 3x: keep
this diagnostic-only until native benefit is measured. Log each group.

### AUDIT-UNIFY01 reviewed shared infrastructure source census
Reviewed actual anchors in multires.cc, multires_sculpt_layers.cc,
subdiv_ccg.cc, sculpt_ops.cc, sculpt_undo.cc, sculpt_paint_color.cc,
sculpt_face_set.cc and draw_pbvh.cc. The common owner observations and
mesh master-write hooks already cross layer, mask, color and Face Set
paths. Mask fine delta and undo resample, prepared paint and L0 draw have
separate channel-specific native anchors. The Face Set visibility and
XPERF draw provider includes alone are not proof of active callers.
CI exports a source-pinned inventory of 16 reviewed call/declaration/include
anchors. Remaining lifecycle work includes explicit mutation lease coverage,
publication receipts and recovery/page-store ownership; no automatic
promotion from include presence. No runtime policy/defaults changed.

### AUDIT-S02n raw analytic response witness
For the exact-level active layer, use the native displacement binding's
PTex/grid mapping, neighbor coordinates and tangent construction to
measure a continuous derivative for one writer component. Restrict coupled
reads to quads; refuse unsupported bindings, texture and mismatched
storage. Other coarse faces yield zero. Propagate the response through the
existing six-stage seam replay; compare all affected outputs with the
rounded finite difference. Log absolute and squared errors, no numerical
acceptance tolerance. Retained-assets CHECK only; the measured Jacobian
and final independent global reconstruction remain the proposal and
acceptance paths. No speedup claim; diagnostic work increases. Native
compile and fixture validation are required before analytic substitution.

### AUDIT-UNIFY02 mutation boundaries
The existing SculptSession owns the opt-in MutationBatchGate. Sculpt stroke
uses try_begin_unbound_probe; multires.cc wraps flush, visibility extract,
mask brush flush, refresh, rebuild, Shape Key transaction, level change,
external reload and higher-level deletion in the shared outer reservation.
PERF02 staged admission already requires the exclusive observation. Add
12 reviewed anchors to the existing inventory (28 total). These are not
native lifetime pins. Direct Polypaint, Face Set and Undo writers have
master-write observations but their participation in the shared outer
reservation is not certified. SparseWriteCoordinator remains a standalone
prototype, not a native grid lock. Do not blanket-wrap nested operations:
map outer callers and reentrancy before adding leases. Keep the current
runtime gate and defaults unchanged until native exclusion tests pass.

### AUDIT-S02o cumulative private seam-group composition
Keep up to three separately accepted groups (six distinct writer samples).
Each trial still starts from the original detached stage, rolls back, and
retains only value copies. Distinct writes are not proof of disjoint output
effects. Independently rebuild the union and require per-slot monotonic
progress against the original baseline, no changes to excluded/protected
outputs. On refusal retain only the first independently accepted group.
The union is still diagnostic and rolled back; existing interior-composition
gate remains mandatory. No claim that gains from individual groups add
linearly or that all connected components have been enumerated.

### AUDIT-UNIFY03 shared receipt-domain observation
Use existing LocalPublicationReceipt protected-payload order for native
master-write token capture, and classify changed/unknown domains. Wire this
observation to explicit Layer Commit. No writer coverage or evaluated
consumption is fabricated: the existing selective_copy_shadow returns full
copy in the absence of independent proof, receipt_issued=0. Existing
KEEP_CCG/DEFER_SYNC behavior is untouched. The T1534 RegionTransaction is
already called by the native base publication path; the F10/F11 canonical
publication boundary and full graph receipt remain scratch protocols.
Next map real graph lifecycle and recovery evidence before issuing any
native receipt. No new authority or runtime defaults.

UNIFY03 follow-up: enable the existing master observation flag in CHECK
only for all eight RC1 recovery cells. Timing and release defaults remain
untouched. Extend the CI source anchor inventory to 32 entries, including
native RegionTransaction preparation and the receipt-domain shadow calls.

### AUDIT-S02p adaptive analytic/numeric trial ranking
Use the complete analytic target matrix as a second proposal source only
when every column was observed and an independent regional perturbation
was checked. Keep the measured numerical constraints and trust limits.
Rank both solutions using the same numeric matrix prediction; no threshold
or tolerance promotion. Try the better predicted solution first, followed
by the distinct alternative if needed. Each model gets at most three
bounded line-search trials with exact independent full reconstruction.
All writes remain private and rolled back. This increases worst-case
trial work; it does not yet replace finite differences or save probe cost.

### AUDIT-UNIFY04/05 shared recovery-domain and categorical storage adapters
RecoveryObservationStamp now derives its domain epochs from the same
MasterWriteObservations token snapshot as the receipt shadow. Explicit
mapping guards differing enum order; exhausted/unknown epochs refuse.
Add lossless detached adapters between categorical recovery images and
immutable pages, preserving implicit visibility's coarse bit, uniform
Face Set metadata and exact materialized bytes. Mixed-domain immutable
snapshot, isolated visibility update, retained Face Set page identity and
historical-root restore are tested. This is scratch storage integration,
not native DNA ownership, native Undo promotion or a new saved format.
The existing native T1534/T1538 fatal evidence/quarantine remains separate
until all native page ownership, generation and closure gates are proven.

### AUDIT-UNIFY06 common CCG/Draw verification producer
Factor the same native-order quad-normal and four-normal accumulation
arithmetic from F22 CCG normal history and F19/F20 Draw provider into one
native header. Preserve input order, float operations, quotas, dense
comparison and fallback. No shared mutable cache or new lifetime claim.
The existing BoundNormalRevisionCache remains standalone: no complete
native read pin or writer/halo coverage certificate. Add eight audited
source anchors (40 total) for actual native recovery quarantine/evidence
and the CCG/Draw verification calls. No dense-buffer removal or default
promotion. Native build and parity still required.

### AUDIT-RC1-A solver safety corrections
Reviewed actual Plan, PTex offsets and native displacement response API.
Refuse seam trials if the baseline already changed protected coordinates;
check old master and live protected positions independently during seam,
union, iterative and combined acceptance. Hidden/full-mask samples no longer
consume interior proposal capacity. Replay revalidates private page ownership
and write admission. Scope/evaluator failures discard retained groups;
only a measured numerical union rejection permits first-group fallback.
Record aggregate full/region probe and full trial counts for seam groups;
these exclude baseline and other A/B lanes, not a total timing metric.
Emit explicit combined outcomes even when interior scope or rebuild fails.
No runtime default or native master publication change.

### AUDIT-RC1-B recovery and storage refusal paths
The detached recovery stage accepted the same candidate/reference address
as byte evidence. Reject overlapping candidate, independent and original
ranges for each page, and saturated generations. Catch allocations in the
pre-write disjointness and staging checks; argument construction remains
caller-owned. Categorical/page adapters check lattice shape and payload
cap before copying; allocation refusal leaves the output unchanged.
Add alias, invalid generation, shape and representation regression tests.
These are scratch primitives: no native DNA migration, no live multichannel
recovery authority, and non-overlap alone is not independent proof.

### AUDIT-RC1-C evidence and exercise accounting
RC1 recovery previously collected solver/frame/receipt logs without a
separate completeness gate. Require the existing RC0 observations,
three per-commit solver work/scope/union/combined/solver/frame records,
bounded group and probe counts, and conservative receipt observations.
Separate missing/malformed evidence from requested feature not exercised;
a safe refusal is not proof of optimization exercise. Controls must not
observe requested-off regional/frame work. Record fixture hashes and
verify each on disk; report whether the four cells of each fixture type
are byte-identical. The current recovery suite does not enforce a shared
fixture or constitute a paired timing benchmark. No production authority.


### RC1 native evidence and D–I follow-up (2026-12-08)
Archive STABLE01_RC1_20261208_014400_283.zip, source c2028cbc9e24:
8/8 cells ran, none certified. Full seam groups counted 54 full probes +
15 full trials per cell; regional ordinary 9 full + 54 regional probes +
24 full trials, protected 9 + 54 + 20. These are scoped counters, not
wall-clock performance. Direct controls unexpectedly used shared frames
(193 ordinary, 80 protected); fixture hashes differed within each group.
Protected GLOBAL and REJECT first commit: 74 protected outputs, old/live
0 changed, old/new 2 changed (grid 579 offsets 20 and 33; full mask),
52 payload differences. The original archive is retained as diagnostic
evidence, not a paired benchmark or authority.

D: explicit STAGED CHECK fast-tangent/frame/retained-assets flags in both
directions. Two neutral preparations (ordinary, protected), checked
provenance and copied byte-identical fixtures within each campaign. No
silent reprepare on missing origin. Check actual recorded flags and
observed use independently. This is still a paired proposal-environment
comparison, not isolated frame-cache timing. Preserve separate timing
and production defaults.

E: regional trial prefilter (BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01).
Keep retained immutable CPU assets through line search, fresh evaluator
and displacement bindings; first trial checks regional/full parity and
whole-surface outside-impact invariance. Later regional-only rejection
may avoid a full rebuild; every potentially accepted trial still uses
the full oracle, union and interior composition gates unchanged. Disable
prefilter on mismatch/failure, use full fallback. Count FULL_MATCH,
FULL_MISMATCH, REJECT_ONLY, FALLBACK. A skip is avoided work, not a speedup
measurement; false negatives remain possible. No global-oracle removal.

F: separate --analytic-first campaign option (STAGED regional CHECK only,
BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01). Derive complete bounded
analytic columns and fixed-output constraints using existing raw-response
and seam replay, form one representable float32 step, require predicted
improvement and fresh full exact protection/monotonic check. Successful
group skips its 3/6 finite-difference columns; unsuccessful proposal falls
back to measured numeric route after rollback. A full rebuild failure or
ownership loss stops the group. Existing trial search remains available.
Budget maximum full trials 22 per commit in this opt-in experiment
(3 groups x 7 trials + 1 union); normal 19 bound unchanged. No acceptance
tolerance relaxation and no native master stores by private solver.

G: bounded conservative overlap-component census (128 targets, 65536
unique output slots, 262144 visits) reuses the reverse Plan and coarse-face
forward closure. Transitive overlap and refusal tested standalone.
Diagnostic-only, not a minimal inverse graph or a certificate of
independence. Current coupled solve still <=2 writers; select larger
component solver design after native census, retain complete writer/halo
closure and independent oracle.

H: S03 scratch repair screens directory/CCG counts, allocation extent and
same-page alias before indexing or restoring payloads. Existing exact
whole-surface repair/rollback gate unchanged. Run stable01-rc0-probe on
new binary to exercise protected GLOBAL/REJECT repair; current RC1 did not
exercise S03. Do not claim protected residual fixed until native evidence.

I: regional evaluator and canonical seam Plan already reuse PERF06/S02
and frame-cache infrastructure. See XPERF convergence memo at
ff485d6fc555464dc001ba6de6895f940e00da96 (ordinary XPERF), EXTREME charter
at 4982132b3082481d04ecbc0b453d4b9defd6ff02. No duplicate provider,
no blanket merge. Inventory exact blobs/callers and lease coverage,
then graduate candidates with native parity and measured benefit. Keep
normal provider, subdivision topology profiling, baking streaming and
residency as separate gates; no full CCG retirement at this point.

Next evidence build: one clean pinned MSVC executable, then
run_perf06_f20_campaign.py --suite stable01-rc1-recovery --repeats 11,
same suite with --analytic-first in a separate root, and
--suite stable01-rc0-probe for S03. Each recovery run shares fixture bytes
within its own group only; do not infer paired timing across campaigns.
Retain all reports including exit 2. Source/standalone CI does not
constitute native compile or benchmark; all runtime defaults unchanged.

## Full distribution gate
Use [STABLE01_CLEAN_FULL_BLENDER.md](STABLE01_CLEAN_FULL_BLENDER.md) for the Windows x64 full official Release configure and device evidence. A stripped build or silently disabled Cycles backend cannot be labelled CLEAN. Configure success is not a render or release pass.


### FIX01-A — independent CLEAN protection repair track
See [STABLE01_CLEAN_FIX01_PROTECTION.md](STABLE01_CLEAN_FIX01_PROTECTION.md). Harden opt-in S03 without default promotion or changes to STAGED; independent native validation required.
