# PERF06 F18 — native evidence and binding refusal localization

Native archive PERF03_NATIVE_20261207_160443_427.rar, binary
ef52279406b88b7181a8cd34b88611044e214e50, SHA256
FBDA5E5E13FC1EA96A60F3E9E0A7DCD570056BBD2A24D2E3976AF7A2C601041C.
All six cells exit 2, diagnostics incomplete. All six reconstruction
reports have hard_invariants true and numeric_acceptance false.
Baseline GLOBAL C02 logs 911 implicit grids retained per commit (3 commits).
All six cells report EXACT_CAPTURED_CHANNELS in all three routes; this is
observational, not general proof C02 is safe by default.
STAGED roundtrip 43 changed samples (34 protected fixture), max ~9.32e-10;
GLOBAL and REJECT roundtrip exact. Independent oracle EXACT, not live parity.
All baseline normal plans pending=2, fully_covered=0, partial=2, outside=0.
Queue union restitch pending=2 planned=4 faces=32 samples=93636,
position_changed=normal_changed=nonfinite=0, consumed=0 authority=0.
Do not duplicate the already implemented queue union or interpret its
exactness as permission to retire the normal queue.
F06 live comparison REFUSED displacement_binding on all three commits.

F18-C splits the existing read-only matcher predicates into static refusal
reasons, retaining short-circuit order, identity comparisons and all
rejections. New optional output is null by default, used only in the
diagnostic live comparison. No dereference of stale layer or face storage;
no change in live publication authority, binding reuse or numeric policy.
Existing aggregate admission reason retained for compatibility.

F18-A: isolate C02 on/off with same F17 binary using existing pilot.
Use identical fixture parameters, --candidate-ab --keep-ccg --reconstruction
--layer-grid-audit --lifecycle --canonical-replay --canonical-oracle-perf06,
only vary --keep-implicit-zero. No default activation until signed zero,
negative weight, legacy/irregular, mixed-channel and descriptor tests.
F18-B/D: retain independent reference and existing queue union; next
localize the 43 live residuals before deciding sparse stores/retirement.
No tolerance relaxation. No native test or new binary executed here.

## F18-B1 — bounded MRGeo sample localization and CI contract repair

The F18-C standalone run 47852457205 failed at the old Python binding
contract: it still searched for the positive sampled-count equality after
F18-C changed it to an explicit negative guard. The test now requires the
count mismatch to reject with layer_count before the final successful return.
The native matcher remains unchanged.

The existing MRGeo comparator already counts boundary/interior changes.
An opt-in bounded detail list (128 records in selected A/B pilot comparisons)
now captures grid, local offset, x/y, boundary, protection, finite status,
changed axes, exact before/after float32 bits and finite distance. Omitted
counts are explicit. Save, reopen, full roundtrip and each commit are kept
separate for GLOBAL/STAGED/REJECT. The default comparison remains unchanged.
This is observation only: not a tangent-space oracle, not PTEX identity proof,
not permission to modify a live CCG sample or retire a queue. C02 remains opt-in;
its same-binary A/B and actual residual localization require the native raw
files. No new native binary is needed to analyze existing MRGeo files.

## F18-B2/D1 — arithmetic and XPERF history convergence

Pinned XPERF d8d94caaf727de3d5f13da8366179163d9a1fe60; EXTREME
826d21843bd48ad7ba7ffa18f8359015c6cee214 (charter only). N2/N3 distinguish
raw producer, strict interior and two-ring history-sensitive band. PERF06
already has independent raw/stitch/queue oracle; do not import a competing
producer, normal queue or master store. Use its existing pre/post snapshot.

Equal-level global reshape assigns CCG positions, bypasses smooth detail
propagation, then uses transform_direction(invert(tangent), D). Regional
stage may use Gram, cached dual or matrix multiplication. The new bounded
read-only comparison reconstructs the native arithmetic in the current
context and compares actual validated selected staged values before stores.
It checks packed/dense indexing, complete selected count, nonfinite/frame
refusal, boundary/interior, and up to 128 exact differing triples. This is
not a detached evaluator or proof of full global parity. Excluded grids and
unselected samples are not tested by this probe. No arithmetic changed.

F18_HISTORY partitions the existing full independent reference comparison
into outer ring 0, second ring 1, and strict interior 2+; it reports live
versus new master and old versus new master, separately for positions and
normals. Ring correlation alone does not establish cause. No native normal
reconstruction or queue consumption. Both probes enabled only in canonical
STAGED CHECK by pilot; explicitly disabled elsewhere, including timing.
Native build/run still required; no C02 promotion or native performance claim.

## F18-D2/F19-A1 — detached normal band and shared tile kernel

XPERF pin d8d94caaf727de3d5f13da8366179163d9a1fe60. Extract N3A's exact two-ring Layout into a bounded
shared-style header (no Store, scope, revision or lease imported). N3B tile
kernel imported unchanged, blob 16a7c9f83733a32049d84210a381d306635ce3be.
Existing PERF06 independent scalar raw normal/stitch oracle is unchanged.
Tile verifies at most eight seed grids and four 16x16 strict-interior tiles
per grid against scalar RAW normals from the same raw quad provider, after
the established preview is complete. Same-provider comparison isolates
kernel arithmetic, not evaluator correctness or native speed. Optional
allocation failure cannot change the prior preview result.

Band packs current live normals bitwise in two-ring layout under 8 MiB
payload cap, checks independent unpack mapping, compares retained and
canonical-overlay-patched band to full independent reference, and counts
interior mismatches and overlay coverage separately. No persistent band
cache, no new generation/ownership claims, no dense retirement, no PBVH
queue mutation. Interior outside the preview still reads dense live data;
EXACT_SHADOW is therefore not virtualized full reconstruction. Actual
post-stitch history across producer changes and native scope/lease remain
open. Both probes inherit F18 diagnostic CHECK-only flag, not timing.
Standalone combined band/tile mapping and budget tests added to CI.
F18-B2/D1 CI 47856168199 passed; native compile/run remains pending.

## F19-A2/B1 — complete seed tile coverage and bounded derived cache

F18-D2/F19-A1 standalone CI 47857236482 passed. XPERF still pinned at
d8d94caaf727de3d5f13da8366179163d9a1fe60; EXTREME still charter only.
No separate N3C cache header exists at these pins. F19-A2 replaces the
8-grid/4-tile sampling prefix with all strict-interior slots of unique
seed grids, under existing 65536 seed-sample ceiling. Distinguish RAW
kernel parity from comparison with the stitched overlay. Both require
complete counts, zero nonfinite and zero bit changes for a match. Not
full global surface coverage or independent native evaluator proof.

F19-B1 adds an isolated serialized fixed-slot cache for derived tile bits.
Explicit owner/view/layout/producer/epoch plus per-grid source revision;
O(1) direct-mapped lookup, collisions become misses, copy-out only.
Checked payload+revision budget, no post-bind allocations, partial tile
extent validation, strict revision monotonicity and permanent retirement
on unknown writes. Same resident key rejects a different complete tile
payload (caller initializes padding); no global immutability proof after
eviction. Caller must independently prove halo/producer/pending-normal
closure and lifetime. No native bind, no pointer-derived identity, no
fake lease, no reuse of master recovery store for derived normals.
Standalone ASan/UBSan tests cover collision, stale inserts, revision,
producer, bounds, signed-zero/special bits, allocation refusal and retirement.
F19-B2 still requires actual native generation/producer and reader census
before a cache can be attached to a live CCG or used by Draw.

## F19-B2/B3 and C1a — producer boundaries and dense read adapter

Targeted source census at 62dde2fa22a2d29d0453c05374d708f1817a0c30: subdiv_ccg.cc allocation and
limit normal evaluation (subdiv_ccg_alloc_elements, eval_grid_element_limit);
full existing evaluation (subdiv_ccg_evaluate_existing_impl, displaced full/
tiled batch and recalc_normals); regional evaluation (evaluate_faces_existing,
shape_key_ccg_stitch_update_normals); raw normal producers (full scratch and
S06 two-row); inner/edge/corner averaging (average_grid_element_value_v3,
accumulator.no, average_grids, average_stitch_faces, stitch_update_normals_reuse).
PBVH Tree::update_normals maps pending nodes to faces, may record position
seam writes and tag neighbors; a face selection alone is not a normal closure.
Pending queues, position edits before normal update, unknown direct writes,
limit vs geometric producer and shape-key paths block persistent cache admission.
This is a targeted census, not exhaustive repository-wide writer proof.

Cache advance_complete accepts independently proven sorted unique grid closure,
validates all entries before changing revisions, rejects stale completion, and
retires on missing/invalid closure within the bound scope. No allocation; no
native caller yet. Existing single-grid API remains for isolated tests. No
claim of native writer coverage or actual lease; future adapter must exclude
readers before source stores. Wrong scope refuses without altering unrelated
cache. New tests include unchanged-grid survival and whole-cache retirement.

C1a migrates both Draw normal upload paths (fused position/normal VBO and
standalone fill_normals_grids, duplicated smooth and regular layouts) to
SubdivCCG::normal_grid_for_read. It returns the identical dense slice with
64-bit offset; no changes to packing, flat/sharp arithmetic, upload, ordering,
threading or ownership. This is a preparatory borrowed dense adapter, not an
alternate provider or dense retirement. Sculpt brush, PBVH and other direct
consumers remain to be audited. Native validation and actual cache attachment
remain blocked on producer/closure/lifetime evidence; no invented revisions.

## F19-C1b/C2a — verified per-call Draw provider and consumer census

F19-B2/B3/C1a CI 47859670674 passed. Opt-in BLENDER_MULTIRES_XPERF_DRAW_NORMAL_VERIFY=1
now permits both smooth normal upload paths to reconstruct one grid in caller-owned
scratch from current positions and dense two-ring band. Exact float32 and finite
comparison of EVERY grid slot against current dense normals before use; mismatch,
unsupported size, exhausted quota or allocation falls back to original dense data.
At most eight grids per upload invocation, at most 65536 samples per grid; no
persistent cache, no fake revision or producer classification, no changed output
bits or dense retirement. Sharp faces still use their original quad arithmetic.
This tests real Draw consumption but requires interactive native validation;
canonical pilot/headless checks do not automatically exercise GPU Draw.
Use opt-in only for correctness, not timing. No native build executed.

Targeted sculpt census: sculpt.cc area sampling (~2168), anchor surface normal
pointer/count identity (~4516,4632,5003–5125), gather_grids_normals (~9940), view
normal factors (~10527), global span layout (~10880); sculpt_undo.cc (~4411) stores
normal snapshot; sculpt_smooth.cc (~598), sculpt_boundary.cc (~806),
sculpt_automasking.cc (~390,980,1762), sculpt_cloth.cc (~982,1836,2296) use normals
for geometry/forces. These consumers cannot be migrated merely by swapping a
Draw adapter. In particular anchor cache uses dense pointer identity and cloth/
undo consume complete snapshots. No modifications to these consumers yet.
Census not exhaustive across brush subdirectories or other Blender modules.
Persistent native cache remains blocked on complete producer, halo, pending queue,
actual read lease and unknown-writer coverage. New standalone test exercises
verified grid assembly, exact bits, fallback on mismatch/nonfinite/oversize.

## F20-A1 — first detached hybrid view with actual dense release

F19-C1b/C2a standalone CI 47860623595 passed. New HybridNormalView combines
existing packed band and fixed-slot normal tile cache. It retains only band,
cache entries and grid revision metadata; no dense normals or borrowed source
pointer. Immutable detached geometry is an explicit caller contract. Cache
persists over repeated reads of the snapshot, not across live strokes. No
new native revision, owner lease, or mutable source authority. Unknown source
changes require retirement and a new snapshot. Budget counts requested backing
payload and cache metadata, not allocator or stack overhead.

Terminal native diagnostic on exclusively owned disposable canonical CCG,
after seam/normal/protection/queue and live evaluator comparisons. Compare every
reconstructed normal against dense bits and finite status. Require full coverage
and lower retained allocation; only then destroy the reference's actual dense
normal allocation, retaining its immutable positions. Replay all grids through
the same cache; report hits/misses, bytes, full count and digest consistency.
The post-release digest is observational; the initial comparison is bitwise.
No live CCG buffer retirement, no changes to Undo, Cloth, Draw ownership,
PBVH queues, persistent master or flags for timed runs. Existing F18 CHECK-only
flag; <=1048576 reference samples, 8 MiB cap, 17 cache slots. Small or
non-reconstructible fixtures refuse safely. Native runtime unverified.
Standalone ASan/UBSan test actually frees its dense allocation and compares
subsequent reads to an independent procedural oracle, including collision,
cache reuse, budget, scope and retirement. No S300 native memory claim.

## F20-A2/B1a — Draw-owned immutable candidate reuse

F20-A1 standalone CI 47861678715 passed. New opt-in
BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY=1 connects HybridNormalView to both
actual smooth Draw upload paths, with eight bounded candidate slots owned by
DrawCacheImpl and shared across calls. Each candidate owns an immutable
position snapshot plus packed band and bounded 17-tile cache. Reuse requires
complete current position bit equality, then EVERY emitted normal must match
current dense finite bits before the scratch is accepted. A changed band or
interior mismatch retires the candidate and falls back. No pointer identity,
no native revision inference, no borrowed span retained across draw calls.
Conservative full candidate clearing on position/topology tags when enabled;
full comparison remains the actual admission gate even if tags are missing.
Mutex serializes candidate access, not native CCG access. Existing Draw read
interval is required. Max eight grids per upload call and 65536 samples per
grid. Prior F19 provider remains separately selectable; default dense intact.

This is cross-call cache lifetime integration, not native cross-stroke reuse
or a memory/performance optimization: immutable position copies and verification
are extra overhead. Standalone test covers actual tile cache hit, changed
positions, changed normal band and interior, nonfinite refusal and reset.
Native interactive Draw and real producer revisions still pending. No live
dense release, no change to Undo/Cloth/Anchor or master. No native build.

## F20-B1b/B2a/B3a/C2 — single cumulative block, verified borrowed reads

F20-A2/B1a CI 47862578585 passed. New separate opt-in
BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY=1 uses a bounded speculative tile
cache with no retained position copies or borrowed pointers. It reads current
positions only during the existing Draw read interval; history-sensitive
band values are read directly from the dense source. Every cached/rebuilt
interior sample must match current dense finite bits, including signed zero.
Stale hit retires this grid candidate and retries once using current positions;
failed rebuild refuses and discards scratch. Other candidate slots survive.
Position tags no longer clear the borrowed candidates, topology tags clear
all. No claimed source revision or native read lease. Existing immutable
snapshot and F19 modes remain available for A/B; borrowed mode takes priority
if multiple flags are set. No dense retirement on live CCG; full comparison
still costs O(grid area). This removes retained coordinate copies only from
this new mode, not the existing immutable mode. Tests cover hits, band-only
changes, stale interior replay, independent candidate survival, nonfinite
and mismatching rebuild. All source access is caller-scoped.

C2 migrates gather_grids_normals, grid front-face factors, regional normal
selection in automasking and Undo capture to the existing dense read facade.
Undo still owns its historical normals; no recomputation of historical data.
Anchor Surface pointer identity and Cloth/global span consumers are not changed.
Native revisions, actual exclusive/read lease and producer closure are not
established by these changes. Live dense release remains blocked until all
consumers/writers are migrated and native parity passes. No native build;
no performance claim. Existing detached release experiment remains opt-in.

## F20-C3/D1a — Anchor/Cloth read migration and native producer census

F20-B/C CI 47863271284 passed. Anchor V52 bilinear sampling now uses the
regional normal facade and rejects unavailable normal data. V5/V4/V3 anchor
transport reads via logical sample/count accessors. Storage identity is
encapsulated but still exactly the old dense pointer comparison; no change
to cache reuse semantics or invented logical revision. Cloth copies the
full existing simulation normal snapshot grid by grid through the facade.
It must retain historical normals; no current-normal substitution.

New opt-in BLENDER_MULTIRES_XPERF_NORMAL_PRODUCERS=1 reports seven known
native producer boundaries (full/region evaluation, raw normals, full/
regional/edge-corner/reused-adjacency stitch), face count, layout and optional
existing lifetime generation (zero when unavailable). Observational only;
nesting is expected, no closure/lease/revision authority. Full source-tree
textual normal access inventory in CI, including brush subdirectories and
other modules; not a C++ alias analysis. Remaining direct reads and unknown
writers are not assumed absent. Native compilation still pending. No live
dense release and no trusted cache attachment before full native evidence.

## F20-D1b/C4 — actual inventory, Shrinkwrap and S300 scope

Retrieved CI artifact PERF06_NORMAL_ACCESS_INVENTORY 16078294785 for run
47864331626 (HEAD 619ccaa89f6dd5cbc43dc8ea27323b8aa5d63a29). 86 direct textual candidates and 34 facade
candidates. 29 multires.cc diagnostic references, 23 subdiv_ccg.cc producer/
layout/diagnostic references, two multires_sculpt_layers.cc references, and
32 remaining candidates in editor and render files. This is not exhaustive
alias analysis and includes non-writers. Crucial new producer: Shrinkwrap
PROJECT along normals computes angle-weighted mesh normals, not the raw CCG
quad-average rule; deform also receives a normal span. Added observation of
both routes before writes/deform, no permission to reconstruct those results
or assign a trusted revision. Existing dense fallback remains mandatory.

C4 migrates scalar Smooth, Draw Transport, Face Set curvature/layout,
Polypaint blur/smear/L0 and regional brush texture reads to logical facade.
No arithmetic or historical storage changes. Other direct consumers (area
sampling, automasking global, boundary, expand, hide/mask, persistent state,
bake and diagnostics) remain. All existing dense allocations retained.

S300 correction: 257^2=66049, so 65536 excluded the target L9 grid. Only
borrowed Draw diagnostic now admits up to 66049 samples; other modes keep
prior bound. Eight-grid quota unchanged; early zero-quota return avoids
additional layout/environment checks in default path. Standalone test covers
all 66049 slots (2040 band, 64009 interior) and oversized refusal. Native
interactive validation and real read leases still pending; no claim of
actual S300 speed or memory reduction. No native build executed.

## F20-D2a — adaptive exact exception tiles

F20-D1b/C4 CI 47865092507 completed successfully, including S300 257x257.
Extend existing HybridNormalView (not a second cache): immutable two-ring
band, fixed-slot derived cache, row-major per-grid tile offset directory and
packed explicit exception tiles. Classify EVERY strict-interior tile against
actual dense bits using the same ordered raw kernel. If any sample differs,
retain the entire clipped tile, not an approximation or an inferred producer.
Reconstructible tiles are evictable; explicit tiles cannot be evicted. Checked
budget includes band, directory, exception payload, cache entries and revisions;
all-explicit cases refuse under a budget below dense bytes. Allocation and
classification happen before dense release. Existing full finite bitwise
precheck still mandatory; post-release digest remains observational.

Opt-in BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS=1 selects adaptive detached
canonical diagnostic; standalone old strict path retained when disabled.
Pilot sets flag only for STAGED CHECK with canonical oracle; not timings.
Report explicit samples/tiles and actual retained requested bytes. Standalone
tests cover mixed exact/exception grids, clipped tile, actual dense deletion,
independent exact replay, all-explicit budget refusal and retirement.

Producer labels are observations: OpenSubdiv analytical normals, geometric
quad averages, Shrinkwrap angle-weighted normals, seam-history values cannot
be inferred from a tile match alone. Adaptive classification permits exact
retention without trusting a producer label. It is immutable, detached only;
no native regional revision, no lease, no live dense removal. Native build
and interactive validation pending. Existing immutable multichannel master
page store is not used as a derived normal cache.

## F20-D2 consolidation — native campaign entry point

No additional live authority introduced. The previously proposed regional
revision/lease and live storage release require actual native evidence:
producer observation and text census do not establish exhaustive write
coverage. Avoid further unvalidated layout changes before the first native
build. F20 adaptive/strict detached paths remain separately selectable.

New run_perf06_f20_campaign.py pins clean tracked source HEAD, verifies the
binary-reported build hash and SHA256, isolates outputs and runs four L4
three-layer canonical A/B cells (ordinary/protected x strict/adaptive) plus
three existing scale-study cells L5/L6/L7. All are sequential; independent
pilot process environments discard inherited experimental flags. XPERF
classification and producer census run only in STAGED CHECK. TIMING uses
existing GLOBAL/STAGED route comparison with XPERF diagnostics disabled.
Native hybrid log additionally reports classification, exact verification
and replay duration; these are diagnostic costs, NOT stroke benchmarks.
Campaign records exact/refused/skipped/incomplete outcomes, preserves raw
logs and existing results, does not promote exit 2 or numeric acceptance.
S300 Draw requires separate interactive verification and cannot be inferred
from headless checks. No new native binary is built by the runner.

From the freshly compiled checkout, example:

```powershell
$head = (git rev-parse HEAD).Trim()
python doc/sculpt_extended/tests/run_perf06_f20_campaign.py --blender $exe --binary-commit $head --root C:\\BlenderDev\\PERF06-F20 --suite all --repeats 11
```

Set $exe to the actual new installation's blender.exe, not an earlier build.
Run requires numpy for canonical comparisons. Keep default operational
buffer dense until native validation, closure and read lifetime work passes.

## F21-A/B/C/D/E — native evidence and controlled correction campaign

Reopened original PERF06_F20_FULL_20261207_173114_113.rar (build 6259dbce95fca8397d5def516a7e01f7d3ac3221).
Ordinary/adaptive and protected/adaptive reconstruction reports show zero
STAGED commit/save changes, then 43/34 roundtrip changes in exactly six grids:
576 (6/6),577 (9/7),578 (13/12),579 (13/7),580 (1/1),583 (1/1).
Ordinary boundary/interior=22/21; protected=26/8; no protected STAGED
roundtrip changes. GLOBAL/REJECT layer_hash changes after reopen; C02 was
not requested in F20. GLOBAL protected first commit changes two protected
positions. All canonical position/normal and queue-union restitch previews
exact. Existing local tangent comparison exact on tested selected samples;
this does not certify forward reconstruction or all producers.

F21 campaign (--suite f21): ordinary/protected x C02 off/on x keep/rebuild
= eight L4 cells using adaptive reference. Reuses existing C02 policy and
explicitly disables BOTH KEEP_CCG and DEFER_SYNC in rebuild control (default
on otherwise). Observe actual LAYER_COMMIT_REFRESH requests. This is a
conservative existing geometry reconstruction control, not a new local
publication repair. Report per-grid residual details, raw persistence and
C02 route evidence; no acceptance relaxation. Three additional scale cells
L5/L6/L7 verify per-stroke edits/published changes and protection-channel
hashes outside measured intervals. This instrumented timing lane changes
cache state/overhead and must not be conflated with prior uninstrumented
measurements. It does not certify raw protected position parity on scale.

F21-D: full hybrid reference scans bypass derived cache (still recompute all
normal tiles and compare exact initial bits); actual dirty grids, sorted
and limited to eight, are primed before release and reread after streaming
replay. Report streamed tiles and hot hits/misses separately; compare hot
initial dense bits and post-release digest. Standalone one-slot test proves
streaming another grid does not evict a hot tile. No cross-stroke lease or
native revision inferred. No live normal buffer release. F21-F remains
blocked by actual writer closure and read lifetime. Native build and GPU
interactive S300 still separate.


## F22-A/B/C/D — F21 native audit and controlled follow-up

Original archive PERF06_F20_NATIVE_20261207_180554.rar, campaign source
807a47e89d44ab73d08ea37e1696ed93048a95a5, suite f21, 11/11 cells with
matching source/binary identity. C02 ON: exact captured channels on all
three routes; OFF: GLOBAL and REJECT mismatch, STAGED exact. C02 does not
remove geometric residuals. STAGED KEEP roundtrip 43 ordinary / 34 protected;
REBUILD zero but shifts differences into commit. No numeric acceptance.
Do not enable C02 or rebuild by default. Protected setup emits one leading
NO_PENDING before the three requested refresh events. F22 normalizes only
that prefix; missing/extra/interleaved markers remain invalid. Mixed flag
pairs report observed request sequence without assuming independent native
semantics. F22 suite: eight L4 cells C02 ON x ordinary/protected x 11/00/10/01;
six L5-L7 verified timing cells fixed vs deterministic offset. Separate
workloads; no retry or promotion of partial timings. Failed stroke retains
attempt stage, input coordinates and available hashes; successful steps
remain separate and partial status explicit. No numerical threshold changed.
Live reconciliation, protected global fallback, native cache revision/lease
and dense-buffer removal remain blocked pending actual writer/reader evidence.

F22-G: bounded four-slot probing replaces direct-mapped derived cache
placement. Prefer vacant/stale entries; on a saturated probe window evict
home deterministically. No extra entry allocation, no capacity or revision
relaxation; same-revision divergent payload still refused if resident.
Forced same-home collision test retains both tiles, exercises invalidation
and stale-slot reuse at unchanged byte budget. Native hot replay hit-rate
improvement is not claimed before the F22 campaign. Detached only.

F22-E1: existing F18 staged-vs-inverse witness does not establish roundtrip
representability. Add a read-only strict-interior forward replay using the
local P/T frame and published candidate active displacement, adding visible
same-resolution layers in evaluator order. Skip unsupported descriptors;
seams and independent evaluator frame differences are outside this witness.
For at most 128 mismatching samples per commit, search the 26 adjacent
float32 triples, count exact bitwise reconstruction, log grid/offset and
omitted count. A failed search is not proof of unrepresentability; a found
candidate is not publication permission. No payload/CCG change or tolerance
relaxation; existing independent full oracle remains mandatory. Diagnostic
cost excluded from timing lane. Native compilation and execution pending.

F22-E2: on the same bounded mismatching interior samples compare float32
prefix/reverse-suffix inversion, double Cramer solve with double legacy
subtraction, and double solve with native float32 prefix and suffix
contributions. Each candidate is rounded to float32 before unchanged
forward replay. Per-sample exact flags, -1 means invalid double candidate.
No solver change or extrapolation to seam or native evaluator parity.
Fix E1 literal backslash-n log delimiters before native runs.

F22-F1: protected CHECK enables bounded global fallback observation on
all routes, using detached old/new master positions and edited live view;
count protected active payload bit changes before exchange separately.
Mask 1 or hidden only, clean mask/hidden channels, equal-level oracle scope.
Keep old/live, old/new and live/new comparisons distinct. Post-store
allocation failure never makes a committed transaction retryable. No payload
preservation policy yet; a mask alone is not writer closure evidence.

F22-H1: reuse MutationBatchGate for a bound, copyable outer read group.
Read, Batch and Exclusive share one admission state; last joined reader
releases exclusion. No unbound reader, no upgrade, no new lock domain.
Standalone regression tests cover stale identity, worker lifetime, writer
and publication exclusion and rebind. Current native adapters deliberately
use unbound diagnostic reservations; LifetimeWitness and MasterWriteObservations
are observational, not native allocation pins or exhaustive writer closure.
Do not connect live normal cache or claim native read safety yet. F22-F1
source-contract regression fixed by retaining audit boundary and adding
bounded fallback observation checks.

F22-H2/H4/H5: standalone gate-bound revision-cache adapter, not native
admission. Gate ownership checks compare reservation control-block identity
as well as binding values. Read group only copies existing tiles; exclusive
caller serializes fills/invalidation. One monotonic write revision for the
independently closed grid list; clean grids retain revision; unknown closure
or producer/storage/layout rebind retires/refuses old cache. Stale fills
refused. Tests cover foreign gate with same numeric IDs, reader exclusion,
selective invalidation, old fill, unknown footprint and storage replacement.
F22-H3 audit: subdiv_ccg.cc has full and regional evaluation, raw-grid
normal production, seam boundary/corner writes and reused adjacency stitch;
draw_pbvh uses a borrowed dense adapter. Census is not alias closure. Existing
MasterWriteObservations and LifetimeWitness are observational and native
MutationBatchGate adapters still use unbound reservations. No native pin,
all-writer certificate, persistent live cache, or dense removal claimed.

F22-I1: native shadow observation reuses VerifiedBorrowedNormalGrid in a
bounded eight-grid history owned by each CCG. At successful local commit
under the existing exclusive diagnostic boundary and matching owner/view,
replay previous resident grids before priming up to four dirty and two
clean controls. Each read verifies every emitted sample against the live
dense reference; stale hits retry via the existing verified provider.
No output is consumed, no dense store, no revision or writer authority.
Generation/layout change resets history; no borrowed source survives.
Separate CHECK-only flag, enabled for F22 matrix, logs phase, grid,
dirty membership, exact/fallback, retry, hits/misses, bytes. Counters after
retry describe the final pass. Standalone history tests cover reuse,
changed dense/quad data, replacement, generation reset and refusal.

F22-J1 audit: the campaign previously captured new forward/protection/shadow
logs without a dedicated observation-completeness status. Require three
forward and shadow observations, verify counts/authority/required per-sample
fields, and require three protected GLOBAL/REJECT observations when applicable.
Numeric mismatch and shadow fallback remain evidence, never geometry acceptance.
Incomplete or refused observations remain explicit; preserve the native error
for all failed phases, including verified timing. Standalone CI at I1 42/42
passed; native MSVC build and all F22 numerical gates remain pending.
