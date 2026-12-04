# AUDIT05L — D4.2A-FIX01 and E2-02 native validation plan

Source checkpoint 10d91db7ba35621ec0e22e291b7d04120118045d. Base 02050be042e98d15786430b402d707fb6f65d69b. AUDIT05K records the prior formal failure. Its matching geometric fingerprints do not substitute for the skipped exact RAW comparison.

## D4.2A-FIX01

Each focused Blender process writes a separate d4-batch.csv in its campaign phase directory. The native emitter serializes records, assigns a contiguous sequence number, flushes records and emits the final native count at normal shutdown. The launcher rejects write errors, absent/empty traces, missing or duplicate events, partial records or dabs, unexpected refusal/success, and a missing or inconsistent footer. Each complete dab requires three busy refusals in sequence with their corresponding before-restore, before-dirty-tag and after-dirty-tag confirmations. The Jacobi activation/no-fallback check and independent exact RAW comparison remain in the gate. Retain both CSV files and their companion logs when sharing the campaign. Keep previous RAW for independent review. This remains a diagnostic probe; the baseline is retained and E3 is unauthorized.

[Actions run 47297237618](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47297237618) passed. The log shows 11 standalone mutation-batch tests under ASan/UBSan, a real C++ emitter stream accepted by PowerShell despite unrelated stdout, and 11 validator cases covering valid and malformed traces. Existing Python checks, launcher syntax and lexical writer census passed. The new block parsed locally. Windows Blender build and execution of FIX01 are pending.

## E2-02 targeted native validation after the pair

Use the same installed Blender from the next campaign. Prepare a disposable Multires fixture in Sculpt Mode with a localized visible populated HR-only layer at total sculpt level and a separate relative Shape Key with localized cage movement. Save it before the cases and reopen for each case. Use a fresh Blender process per case with trace flags established before launch. Capture console output and pin the same build and initial fixture. Use a breakpoint in BKE_subdiv_ccg_evaluate_faces_existing to confirm route independently of stdout when logs are incomplete.

| Case | Setup and action | Required positive route |
|---|---|---|
| Layer Delete | Set BLENDER_LAYER_RESP_TRACE=1; leave BLENDER_LAYER_DELETE_FORCE_REBUILD unset. Delete an effective HR-only layer with no base contribution and with Sculpt Shrinkwrap disabled. | [LAYER_DELETE] mode=PARTIAL_CCG, effective=1, base=0, highres=1 and positive faces. A separate disposable full-rebuild control can use BLENDER_LAYER_DELETE_FORCE_REBUILD=1. |
| Local Shape Key | Set BLENDER_SHAPEKEY_LOCAL_TRACE=1. Change a relative key from zero to a nonzero value in Sculpt Mode while the local support is valid and the initial pose is identical. | [SHAPEKEY_LOCAL] for the intended key with a positive affected face count and entry through the regional evaluator. A global rebuild does not exercise E2-02. |
| Layer strength regional fallback | Set BLENDER_LAYER_RESP_TRACE=1 and BLENDER_SCULPT_VISIBLE_DIRECT_DELTA=0 before launch. At total sculpt level, change the strength of the visible populated layer. | [LAYER_STRENGTH_LOCAL] mode=LOCAL reason=V1_FALLBACK with positive updated faces and PBVH nodes. DIRECT_DELTA or GLOBAL_FALLBACK does not exercise this case. |

For each case, collect pre/post CCG/PBVH identity and baseline/proof state at the evaluator in a debugger if symbols are available. Confirm that nonempty valid regional evaluation retires old proof before writes, retains the CCG for the regional call, and leaves pending-footprint state unmodified at the invalidation point. Capture affected seam destinations and PBVH coverage. Then perform a fresh stroke, commit, undo/redo and save/reopen the disposable blend. Check fresh independent reference, pending flags, exact persistent/reopened data and untouched protection channels using comparable snapshots. Mark incomplete if the route, stale proof, or required comparisons cannot be observed. The focused D4 pair does not exercise this E2-02 matrix. D4.2B, D4.3, D4.4 and E2-01 remain open.

## Incremental compile and focused pair

```powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$build = Join-Path $root 'build-t15-20261202_215951'
$commit = '10d91db7ba35621ec0e22e291b7d04120118045d'
$dirty = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Checkout unavailable or tracked changes present' }

git -C $src fetch origin refs/heads/audit/t1539-d4-batch
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }
git -C $src switch --detach $commit
if ($LASTEXITCODE -ne 0) { throw 'Checkpoint switch failed' }

$started = Get-Date
$tests = Join-Path $src 'doc\sculpt_extended\tests'
$launcher = Join-Path $tests 'run_t153_audit04.ps1'
& $launcher -Root $root -SourceDirectory $src -BuildDirectory $build -ExpectedCommit $commit -Modules parallel -SmoothJacobi -D4Batch

$campaign = Get-ChildItem -LiteralPath $root -Directory -Filter 'T153_AUDIT04_CAMPAIGN_*' |
    Where-Object { $_.CreationTime -ge $started.AddSeconds(-1) } |
    Sort-Object CreationTime -Descending | Select-Object -First 1
if (!$campaign) { throw 'New campaign not found' }

$identity = Get-Content -LiteralPath (Join-Path $campaign.FullName 'identity.json') -Raw | ConvertFrom-Json
$gate = Get-Content -LiteralPath (Join-Path $campaign.FullName 'AUDIT04_VALIDATION.json') -Raw | ConvertFrom-Json
if ($identity.source_head -ne $commit -or $gate.result -ne 'PASS_SELECTED_DIAGNOSTICS' -or
    $gate.modules.parallel.result -ne 'PASS_DIAGNOSTIC' -or $gate.production_authority -ne $false) {
    throw "Focused gate failed. Inspect $($campaign.FullName)"
}
foreach ($phase in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {
    $trace = Join-Path $campaign.FullName "$phase\d4-batch.csv"
    $dabs = & (Join-Path $tests 'validate_t1539_d4_trace.ps1') -Path $trace
    Write-Host "$phase D4 dabs $dabs"
}
$campaign.FullName
```

## Continuazione nella chat normale di ChatGPT

Incolla il prompt qui sotto nella nuova chat. Se hai eseguito il blocco PowerShell, allega un archivio della nuova cartella `T153_AUDIT04_CAMPAIGN_*` con `identity.json`, `phase_status.json`, `AUDIT04_VALIDATION.json`, entrambi i `d4-batch.csv` e i log disponibili. Se il test si è fermato prima, allega i file prodotti fino all'errore. Conserva sul PC la cartella RAW corrispondente.

> Riprendi Blender Sculpt Extended dal branch `audit/t1539-d4-batch` di `Brunoarmeni86/Blender-Sculpt-Extended`. Leggi AUDIT05L e AUDIT05K. Il commit sorgente della campagna FIX01 è `10d91db7ba35621ec0e22e291b7d04120118045d`. Verifica l'identità della build, entrambi i tracciati D4, l'attivazione di Jacobi senza fallback e l'esito del confronto RAW esatto della coppia. Se mancano dati o il gate fallisce, individua il primo controllo senza evidenza o il primo errore. Se la coppia passa, resta da eseguire la matrice E2-02 su Layer Delete, Shape Key locale e fallback regionale del peso layer descritta in AUDIT05L. Mantieni la baseline globale come riferimento indipendente ed E3 non autorizzato.
