# AUDIT09 — Native checkpoint and dependency gates

## Native evidence verified on disk

Both campaigns refer to native source `052e99f2c352f6e581af5b643986a90b3340104d` and the same executable. Its independently recomputed SHA-256 is `020DFA9DCEACFF6BD59251CE546EC63E220991E6705CE4EC729F2636E7C9C3E3`. Both RAW directories and the installation remain in place.

| Campaign | Result |
|---|---|
| 153240 | Nine selected diagnostic modules passed and the D4 pair completed 320 dabs per side. CCG logs contain early/late markers, but exit-code capture failed. Recovery Control stopped at `State differs: positions_hash` after template save. R3 blocked. |
| 170132 | Focused FIX01, test source `b00b86d35040a772a6a92271224c3b89a02b8f91`, same binary. Parallel and recoveryfatal PASS_DIAGNOSTIC, 320 dabs per side. CCG control/early/late completed with the expected fault markers. Detached replay and Fresh Evaluator passed in their fixture scope. No production authority. |

Candidate master, independent control master and master after template save each hash to `29b6a882bb3cbdc8800d4973e3fa88389789e7179a4a36a15c3814b803e93832`. The two independent Fresh Evaluator RAW files each contain 441,292,840 bytes and hash to `A208FE170C3BEF81358CE57CC478558369B7ECAFD849D86107AC6D6A7044497F`. Direct inspection of the reference found 6144 grids and zero partial masks, full masks and hidden samples. The native template-save comparison reports 66 changed boundary samples, maximum distance 2.2737367544323206e-13, with unchanged persistent master. Keep this numerical reconstruction observation separate from exact detached replay and Fresh Evaluator equality.

## AUDIT09 implementation and scope

- R3 channel claims now require measured fixture coverage. Mask is NOT_TESTED unless partial and full masks were both present and protection compared exactly. The reference comparator test covers empty, partial-only, full-only, mixed and mismatched masks. Visibility, Polypaint, Face Sets, Sculpt Layers and new SculptSession projection remain outside this native checkpoint.
- R4 has an isolated transaction simulation with independent-reference input, owner/generation and layout gates, nonblocking admission, shared-mesh refusal, staged publication, rollback and quarantine; it keeps Undo and Redo histories in the pure fixture model. It neither generates a native oracle nor replaces real Blender resources.
- E2 source census identified the pending Layer Weight publication refusal, Layer Merge's post-mutation rebuild, and the level setter's mask synchronization before a fallible rebuild. Existing regional Layer Delete/weight/Shape Key diagnostics need exact native positive and negative fixtures with independent affected and unaffected samples. Revisit external reload, CCG/PBVH, visibility/mask/paint/Face Sets, Undo/MemFile and shared owners before calling the writer census complete.
- Persistent resource generations must track owner and modifier identity plus topology, layout, storage, payload, evaluator and view epochs. The R4 model tests stale values independently. Native notification ledgers and pointer witnesses do not yet constitute persistent revisions or protect resource lifetime. Mandatory Depsgraph eviction after publication refusal and topology-triggered CCG reset remain open. No blocking wait or lock per sample introduced.
- E3 keeps the independent dense oracle. Existing sparse prewrite/coverage shadow remains diagnostic. Classify dense allocations separately for baseline oracle, evaluated views, rebuild scratch, Undo and detached recovery before removing any copy. R3 and E2/D4 native gates precede R4 replacement; broader writer coverage and independent shadow parity precede E3.
- VME-R01–R04 assessed at research/vme-l9 `9ace444dc72146ad977ed559d8a3cd53bcfd8ad3`. Keep sample IDs separate from address, storage and view generation; preserve stored seam duplicates and native ordered binary32 stitching when evaluating aliases. Categories must not be averaged. VME01 addressing and VME02-A stitching are standalone research; the next useful native comparison is a leased immutable L5/L7 sampler against the dense oracle. No L9 allocation or production merge.

## Reproduce the R3 evidence-gate change without recompiling

The test-only pin `f0aa28e629499010782caecbab9bc151f8ecbdc5` is used because the reuse guard admits test/doc changes only. Later research and runtime files do not qualify. Protect both existing campaigns; the launcher writes a new timestamped run.

```powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$pin = 'f0aa28e629499010782caecbab9bc151f8ecbdc5'
$old = Join-Path $root 'T153_AUDIT04_CAMPAIGN_20261204_153240'
$dirty = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Checkout unavailable or dirty' }
git -C $src fetch origin refs/heads/audit/t1539-recovery-screening
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }
git -C $src switch --detach --no-overwrite-ignore $pin
if ($LASTEXITCODE -ne 0) { throw 'Cannot switch safely' }
& (Join-Path $src 'doc\sculpt_extended\tests\run_t153_audit04.ps1') -Root $root -SourceDirectory $src -ExpectedCommit $pin -RecoveryRetest -ReuseBinaryFromCampaign $old
```

R4 automatic and E3 are disabled. Keep the existing independent baseline.

## Layer Weight runtime correction

Source `4c95f39cb84aae86bc7fcaf3ad2d7aefb4e0674e` fixes the precommit refusal branch. It reports the matching modifier and exits before changing REC or layer strength, with no explicit rebuild and no automatic RNA dependency update. Accepted paths retain explicit dependency tags and outside-Sculpt geometry evaluation. The 19 admission/storage source-contract tests passed locally, including three for the refusal route and its RNA registration. Native build and fault injection are still required. Layer Visibility, Layer Merge, Sculpt Level mask synchronization and the post-change regional fallback are separate cases. The native mask MutationLedger is currently created per flush. A new stamp each call cannot protect a borrow across operations. Retain the existing ledger and witness as separate components until complete native lifecycle hooks exist.

Revalidated the local 170132 CSVs with the D4 lifetime validator, 320 dabs on each side. Both traces have SHA-256 `577EF8AEF97DC564A2635BEAB7C3840A7E2A9DFA213B488E280D02F4A185207B`. Re-ran the CCG log validator successfully on control, early and late. Source-contract and fixture checks do not certify mandatory eviction, resource pinning or native writer admission.

For the Layer Weight runtime change use a new incremental build at the source above. In the previous PowerShell block set the pin to that source and replace the final launcher arguments `-RecoveryRetest -ReuseBinaryFromCampaign $old` with `-Audit08`. That existing campaign still needs a separate E2 Layer Weight refusal fixture to reproduce pending edits and compare REC, weight, view and persistent hashes before and after the refused operation.

## Ripresa della build AUDIT09

Il commit da compilare è 4c95f39cb84aae86bc7fcaf3ad2d7aefb4e0674e. Actions 47377695401 è PASS. L'ultima campagna osservata sul PC è 170132, precedente alla correzione Layer Weight. Compilazione e verifiche native del nuovo commit restano da eseguire.

~~~powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$build = Join-Path $root 'build-t15-20261202_215951'
$fixture = Join-Path $root 'PP08_L7_FIXTURE.blend'
$commit = '4c95f39cb84aae86bc7fcaf3ad2d7aefb4e0674e'
$baseline = Join-Path $root 'install-t153-audit04-20261204_153240\blender.exe'
$expectedHash = '020DFA9DCEACFF6BD59251CE546EC63E220991E6705CE4EC729F2636E7C9C3E3'
if ((Get-FileHash -LiteralPath $baseline).Hash -ne $expectedHash) { throw 'Baseline hash mismatch' }
$tracked = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $tracked.Count) { throw 'Checkout unavailable or tracked changes present' }
git -C $src fetch origin refs/heads/audit/t1539-recovery-screening
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }
git -C $src switch --detach --no-overwrite-ignore $commit
if ($LASTEXITCODE -ne 0) { throw 'Cannot switch safely' }
try {
    & (Join-Path $src 'doc\sculpt_extended\tests\run_t153_audit04.ps1') -Root $root -SourceDirectory $src -BuildDirectory $build -Fixture $fixture -ExpectedCommit $commit -Audit08
} finally {
    if ((Get-FileHash -LiteralPath $baseline).Hash -ne $expectedHash) { throw 'Validated baseline binary changed' }
}
~~~

Per proseguire in un'altra chat, apri questo rapporto e allega i log della nuova campagna anche in caso di errore. Verifica prima identity.json, phase_status.json e AUDIT04_VALIDATION.json. Conserva i RAW. La prova mirata del rifiuto Layer Weight richiede ancora la fixture E2 dedicata. Mantieni R4 automatico ed E3 bloccati.
