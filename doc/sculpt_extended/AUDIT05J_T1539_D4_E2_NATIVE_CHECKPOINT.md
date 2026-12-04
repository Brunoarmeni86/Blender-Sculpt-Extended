# AUDIT05J — D4.2A and E2-02 native checkpoint

2026-12-04 Europe/Rome. Reviewed remote HEAD db1d0ed8cf0c1576e9d2ee6e4eb34e6f4f6d0e59. Native candidate 3d23b501d8733d9aa6408ae616fc955de2f00f0f. The local checkout was observed at D3 FIX01 07b79b9a1647770d6f8386f94aa153b1731ca83f. The existing VS2022 CMake cache points to the intended source path. Fixture hash and prior FIX02 identity match the launcher, and both prior flag files exist.

## Source and retrospective

E2-02 now shares the full evaluator's publication-evidence invalidation with the regional CCG evaluator. The regional call performs it after the empty-mask and layout checks, before writes and stitching. It retires stale baseline evidence and regional proof and invalidates the sparse shadow when enabled. It preserves dirty footprints and flags. The global independent baseline mechanism remains the reference.

Three callers were identified in the local source and reviewed against remote source: Layer Delete, local Shape Key refresh and the layer-strength regional evaluator fallback. Each updates evaluator inputs before the call and tags PBVH/bounds afterward. Direct strength delta is separate. Native follow-up on a disposable fixture should exercise all three, confirm actual regional activation and retained view, then perform a fresh stroke and commit with independent reference, seam closure and exact persistence checks.

D4.1 controls exclusion for tokens and joined worker copies. Tokens retain control state only. D4.2A starts after stroke_modifiers_check and encloses restore, symmetry/brush and nested normal/seam calls through flush_update_step. Full flush acquires exclusive before the clean fast path. Mask-only publication is separate. BEGIN refusal propagation, exception behavior at native entry points and allocation of control state when disabled remain open. The three injections are synchronous inside the dab. BEFORE_RESTORE does not guarantee a clean interval, and BEFORE_DIRTY_TAG is outside the individual store-to-journal gap. Standalone worker ordering cannot establish native scheduling or lifetime.

E2-01 remains open: translations and Cloth write coordinates before merging dirty footprints, and mismatch recovery can erase prior metadata. PBVH seam has a more conservative mismatch path. Reject incomplete evidence without losing the full recoverable dirty data and verify stale nonempty metadata and exact retry. Additional E2 gaps include seam-expanded PBVH destinations, raw span aliases, GPU writeback/joins and Undo mutations before unchecked rebuild. Mask and geometry can complete independently; atomic operations need an explicit contract.

## Checkpoint decision

Validate the uncompiled D4.2A bridge plus the bounded evaluator fix before widening D4.2B to filter modal apply/cancel, transform restore, Cloth simulation and independent seam work. D4.3 still needs authority over the MeshRuntime-owned CCG, borrowed SculptSession view, PBVH and storage through depsgraph replacement, Undo and modifier/external reload. D4.4 still needs an exclusive native compare/prepare/rollback/rebind/retire boundary covering those writers. A gate associated with an obsolete session or CCG cannot make those operations safe. E3 remains unauthorized.

## Verification

[Actions run 47233060172](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47233060172), job 144704910676, successful. Logs show 80 standalone C++ cases, including 11 MutationBatch cases, with ASan/UBSan. Python checks, PowerShell launcher parse and checkout writer census passed. Census artifact 15787427944 is a lexical inventory. Four static ordering checks passed for the evaluator invalidation and existing validation returns. Historical D4.1 and D4.2A standalone job status independently confirmed in runs 47231756159 and 47232251069. Blender compilation and evaluator execution are pending; the prior focused native PASS remains pinned to D3 FIX01.

## First native run

The launcher incrementally reuses the configured build and creates a timestamped install. It verifies source/binary identity, fixture and prior flags. Both logs must show J07A Jacobi activation and zero LEGACY_FALLBACK. Require BEFORE_RESTORE, BEFORE_DIRTY_TAG and AFTER_DIRTY_TAG each refused=1, equal positive counts, three FLUSH_BUSY refusals per dab, no BEGIN refusal and independent exact pair parity. Retain reports and RAW. This run exercises D4.2A; targeted regional evaluator validation and isolated clean/store/journal injections remain open.

```powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$build = Join-Path $root 'build-t15-20261202_215951'
$commit = '3d23b501d8733d9aa6408ae616fc955de2f00f0f'
$dirty = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Checkout unavailable or tracked changes present' }
git -C $src fetch origin refs/heads/audit/t1539-d4-batch
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }
git -C $src switch --detach $commit
if ($LASTEXITCODE -ne 0) { throw 'Checkpoint switch failed' }

$started = Get-Date
$launcher = Join-Path $src 'doc\sculpt_extended\tests\run_t153_audit04.ps1'
& $launcher -Root $root -SourceDirectory $src -BuildDirectory $build `
    -ExpectedCommit $commit -Modules parallel -SmoothJacobi -D4Batch
$campaign = Get-ChildItem -LiteralPath $root -Directory -Filter 'T153_AUDIT04_CAMPAIGN_*' |
    Where-Object { $_.CreationTime -ge $started.AddSeconds(-1) } |
    Sort-Object CreationTime -Descending | Select-Object -First 1
if (!$campaign) { throw 'No new campaign found' }
$identity = Get-Content -LiteralPath (Join-Path $campaign.FullName 'identity.json') -Raw | ConvertFrom-Json
$gate = Get-Content -LiteralPath (Join-Path $campaign.FullName 'AUDIT04_VALIDATION.json') -Raw | ConvertFrom-Json
if ($identity.source_head -ne $commit -or $gate.result -ne 'PASS_SELECTED_DIAGNOSTICS' -or
    $gate.modules.parallel.result -ne 'PASS_DIAGNOSTIC' -or $gate.production_authority -ne $false) {
    throw "Focused gate failed. Inspect $($campaign.FullName)"
}
$campaign.FullName
```

## Continuazione nella chat normale di ChatGPT

Incolla il prompt qui sotto nella nuova chat. Se hai già eseguito il blocco PowerShell, allega un archivio della nuova cartella `T153_AUDIT04_CAMPAIGN_*` con i JSON e i log, anche in caso di errore. Conserva la corrispondente cartella RAW sul PC per eventuali confronti mirati.

> Riprendi Blender Sculpt Extended dal repository `Brunoarmeni86/Blender-Sculpt-Extended`, branch `audit/t1539-d4-batch`. Leggi per intero questo rapporto AUDIT05J e il task `doc/sculpt_extended/TASK_CODEX_T1539_D4_E2_NATIVE_GATE_20261204.md`. Il commit sorgente da compilare e verificare è `3d23b501d8733d9aa6408ae616fc955de2f00f0f`.
>
> Se ho allegato i rapporti della campagna, verifica anzitutto il commit in `identity.json`, poi il risultato di `AUDIT04_VALIDATION.json` e i log delle due esecuzioni. Cerca attivazione Jacobi senza fallback, rifiuti D4 attesi e parità esatta della coppia. Se la campagna si è interrotta, individua il primo errore dai log di compilazione o di esecuzione. Se la campagna manca, recupera il blocco PowerShell già riportato qui per eseguirla sul PC.
>
> Anche se la coppia passa, considera ancora aperta la prova nativa mirata di E2-02 su cancellazione layer, Shape Key locale e fallback regionale del peso layer. Usa il risultato per decidere il prossimo passo tra quella prova, la correzione di eventuali regressioni e l'estensione prudente a D4.2B. Mantieni la baseline globale come riferimento indipendente, E3 non autorizzato e lo stato di release in attesa di evidenza nativa.
