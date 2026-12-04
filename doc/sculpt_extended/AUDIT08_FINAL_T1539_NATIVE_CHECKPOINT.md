# AUDIT08 FINAL — diagnostic build checkpoint

Branch audit/t1539-recovery-screening. Source 6724b038bb7057f5a9623c3bfb2371e20fdb3085; prior source fc9d9c7cfc1e5ecb20a92b40977e7786f351bce8. The mandate head 50d8aca9ade1db48dc646dc9c744c48552aa8498 adds the final task to the prior report. The installed native baseline fcefe6e9248b022fb34de28e0f41e7858dc1e0f0 and fixture were verified locally by SHA-256. Neither was modified. Local checkout assembly and compilation were not attempted: the native source/build roots are outside the write sandbox, and the previous direct Git lookup failed DNS. This is diagnostic source readiness, not native acceptance.

## Implemented and reviewed

- The only tracked external reload caller was the Multires RNA filepath setter. It wrote the new path before flush or admission and tagged geometry unconditionally. The kernel now accepts the path as part of the checked operation, holds the existing scoped gate through invalidation when the probe is active, and changes the path only after the refusal checks. It refuses worker/evaluated calls, shared data, bound/active Sculpt views and unsupported layered data before changing storage. RNA tags geometry only on success. This conservatively requires releasing the live Sculpt view first. External file read/replacement and masks need a native fixture; successful admission does not prove that the target file contains valid data or implement storage rollback.
- The layer cache path resolves the evaluated counterpart by persistent modifier UID before publishing. The original/same-object case avoids a self-copy. A UID is modifier identity within this stack, not a CCG, layout or storage generation. Copy-on-write layout guard for base/mask remains as in AUDIT08. Mixed-domain partial writes and COW refresh are for native validation.
- Optional cache release verifies main-thread admission before reading the session. Sculpt Mode exit refuses active Multires stroke/filter/expand before the pending flush; ordinary exits still flush and return refusal before teardown. Legacy Mask/Face Set extraction now propagates this result before evaluating Depsgraph or copying a mesh. The HR extractor already checked the result. The generic mode-data cleanup helper still ignores the bool and requires a separate outer status contract. The tracked prior native source census identifies mesh_data_update, object evaluation reset, COW runtime backup, edit/conversion, render and final destruction as mandatory or legacy callers; those paths retain their existing teardown policy.
- Mandatory Depsgraph eviction after publication refusal is still a P0 blocker. No generic detached evidence for every dirty channel is available at that boundary. The void callback cannot simply stop; changing its semantics needs native reproduction and proof of a recoverable scheduler boundary. The existing diagnostic exclusion and witnesses do not pin SculptSession/CCG/PBVH, establish worker quiescence, or provide generation coverage for evaluator Mesh, modifier, layer, mask and MDisps borrows, including same-address replacement.
- AUDIT08 now launches three separate small UI processes for CCG control, early and late faults, with explicit flags, deadline, exit status, fault markers, native fingerprints, CCG visibility and no pending evidence. This is a factory Multires fixture, without a visible L0 layer. Fingerprint equality and process exit do not prove exact persistent bytes or absence of allocation defects; the guarded allocator/sanitizer and L0 variants are separate. No extra dense array is staged.
- The consolidated validator requires the full selected module set and all five additional native phase completions. R3 verifies actual pinned build/template/candidate identity, exact geometry and protection comparison, and false production authority/owner replacement. Visibility, Polypaint, Face Sets and fresh SculptSession are explicitly NOT_TESTED. The mask comparison keeps the existing template limits; a nontrivial masked fixture has not been proven.
- The factory MemFile late refusal and history-prune fixture and the Multires Undo refusal checks remain required. Grouped/initialized/companion steps, disk Undo and transactional rollback across all channels remain open. No speculative Undo implementation was added.

## Native scope still open

| Area | Remaining evidence |
|---|---|
| Shared mesh and checked eviction | Show rejection with retained original/edit-view and exact dirty evidence; show success on a clean separately released view. Exercise the generic mode-data cleanup contract before widening the guard. |
| External data | Native old-path/old-bytes retention on refusal, valid replacement/reload, and separate external displacement/mask/borrowed-shadow case. |
| E2 | Exact Layer Delete, local Shape Key, regional weight fallback, mode/level changes, Undo/Redo and save/reopen, including seam and PBVH destinations. Use the existing AUDIT05L route criteria and compare persistent/protection data on disposable fixtures. |
| R3 and L8 | New SculptSession with nontrivial projected hidden/masked/paint/Face Sets evidence; bounded L8 memory/latency fixture after L7 evidence. No performance claim. |

R4 automatic and E3 are blocked. The independent global baseline remains in force. Passing the consolidated diagnostics does not close the above native cases.

## One incremental build and campaign

Retain the two campaign trees indicated by the launcher (reports and RAW). It installs to a fresh timestamped directory and requires AUDIT08_AUTOMATED_DIAGNOSTICS_PASS.

```powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$build = Join-Path $root 'build-t15-20261202_215951'
$fixture = Join-Path $root 'PP08_L7_FIXTURE.blend'
$baseline = Join-Path $root 'install-t153-audit04-20261204_122958\blender.exe'
$baselineHash = 'D81646A117E8017E41168F302D54D150A7867ACFDA8961F76D4AAE97ECFFA5FC'
$commit = '052e99f2c352f6e581af5b643986a90b3340104d'

if ((Get-FileHash -LiteralPath $baseline -Algorithm SHA256).Hash -ne $baselineHash) {
    throw 'Validated baseline binary does not match the recorded hash'
}
$tracked = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $tracked.Count) {
    throw 'Checkout unavailable or tracked changes present'
}

git -C $src fetch origin refs/heads/audit/t1539-recovery-screening
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }

git -C $src switch --detach --no-overwrite-ignore $commit
if ($LASTEXITCODE -ne 0) { throw 'Cannot switch safely to AUDIT08 FINAL' }

try {
    $launcher = Join-Path $src 'doc\sculpt_extended\tests\run_t153_audit04.ps1'
    & $launcher -Root $root -SourceDirectory $src -BuildDirectory $build -Fixture $fixture -ExpectedCommit $commit -Audit08
} finally {
    if ((Get-FileHash -LiteralPath $baseline -Algorithm SHA256).Hash -ne $baselineHash) {
        throw 'Validated baseline binary changed'
    }
}
```

## Verification completed

[Actions 47349152399](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47349152399) passed on the pinned source. Reviewed job log: C++ standalone ASan/UBSan, Python source contracts and comparators, PowerShell launcher parse and 11 AUDIT08 validator cases, writer census. Local PowerShell parser and validator self-test passed. Earlier CI caught an interim PowerShell syntax problem; the final checkpoint includes the fix. Native Blender compilation, memory use and run results remain pending.

## Follow-up — external displacement file preflight

Updated diagnostic build source 641c1f7cf5804f3b5b1f752ef63c22346fd8a334. The kernel resolves the candidate with the same path rules as the reader and checks that the CustomData directory opens, contains the required external displacement entries and allows seeking to them before retiring resident grids. The operation retains the old path and resident storage on preflight refusal. This check reads metadata only; payload compatibility, truncation past the offset and replacement between preflight and reload remain native concerns.

[Actions 47349892712](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47349892712) passed, including the new source regression for a bypassed preflight. Use the updated source pin in the PowerShell block. Native build and run still pending. For a disposable external fixture, verify missing path / invalid directory / missing displacement entry refusals and a valid control, comparing pathname and resident native fingerprint before and after each refusal. Retain the existing baseline and keep R4 automatic and E3 blocked.

## Continuazione in un'altra chat

> Riprendi Blender Sculpt Extended dal branch `audit/t1539-recovery-screening` di `Brunoarmeni86/Blender-Sculpt-Extended`. Leggi per intero questo rapporto AUDIT08 FINAL, incluso il follow-up sul reload esterno. Il commit sorgente da compilare è `052e99f2c352f6e581af5b643986a90b3340104d`. Usa il blocco PowerShell del rapporto con `-Audit08`, il build VS2022 esistente e una nuova installazione diagnostica.
>
> Se allego una campagna, verifica commit, identità del binario, esiti dei moduli, i tre casi CCG, MemFile e R3. In caso di errore individua la prima fase fallita. Anche con la campagna verde, restano aperti l'eviction obbligatoria di Depsgraph dopo un rifiuto, i casi E2, la validazione nativa del reload esterno e i canali R3 marcati NOT_TESTED. Mantieni R4 automatico ed E3 bloccati, la baseline globale e il binario nativo già validato.

Allega la cartella dei rapporti della nuova campagna, anche se interrotta. Includi il manifest, `phase_status.json`, `AUDIT04_VALIDATION.json`, i CSV D4 e i log disponibili. Conserva i RAW sul PC.

## Windows compile fix

Campaign 20261204_150615 built 6724b038 and stopped at MSVC C3861 in multires.cc because STRNCPY lacked its declaring header. No native test phase started. Source 052e99f2c352f6e581af5b643986a90b3340104d explicitly includes BLI_string.h and includes the later external directory preflight. Reuse the incremental build with the above pin.

[Actions 47354480544](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47354480544) passed on `052e99f2c352f6e581af5b643986a90b3340104d`. On the local PC the latest observed campaign is still `T153_AUDIT04_CAMPAIGN_20261204_150615`. Its build manifest confirms the older pin `6724b038bb7057f5a9623c3bfb2371e20fdb3085`, and its phase status is empty. The corrected Windows build and native campaign remain pending. Resume with the PowerShell block above and attach the new campaign logs even if it stops during build.
