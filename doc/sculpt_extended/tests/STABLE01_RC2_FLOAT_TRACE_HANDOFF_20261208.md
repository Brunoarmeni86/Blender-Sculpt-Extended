# STABLE01 RC2 float trace handoff

The audit branch `audit/stable01-rc2-native-preflight` holds the source, launcher and replay for the next native diagnostic. The cumulative release campaign used `61f75664c6f5a0e493cdeabbb27dc3dc2771c34d` and completed 42 native configurations. Its 42 STAGED lifecycle checks reproduced the reconstruction drift after a level cycle. The RC2 Full Direct fixtures show 45 ordinary and 36 protected differences on reopen, with a maximum distance near `9.33e-10`. Undo, Redo and save matched bitwise in the observed routes. Keep all existing numerical, protection and publication gates.

## Evidence already verified

- [Cumulative native audit](STABLE01_RC2_NATIVE_AUDIT_20261208.md) records the release build identity, 42 configuration results, fixture hashes and pristine numerical comparisons.
- [First divergence review](STABLE01_RC2_FIRST_DIVERGENCE_20261208.md) joins the native F22 float32 forward replay to the raw reopen residuals. Every strict-interior residual was already present before seam stitching, 21 ordinary and 8 protected. Existing shadow alternatives correct 10 and 2 of those interior sites respectively. The 11 ordinary and six protected sites remaining on the third commit are the first target for the new trace.
- Commit `dd033896e2f9942861677bfaf76c9848a7ae8322` assigns the D4 sidecar path to enabled subprocesses. Commit `e735ccc48af26f0b51ad4643cc05d8f6265f6211` adds the opt-in `BLENDER_MULTIRES_LAYER_F22_FLOAT_TRACE` records in the existing F22 replay. The modified `multires.cc` compiled to an object with the VS2022 Release flags. The Python replay passed synthetic exact-candidate, bounded-miss and bit-mismatch checks. The PowerShell launcher parsed successfully.

## Run on the Windows workstation

From a clean checkout associated with the existing VS2022 build tree, fetch and select the audit branch. Then run the launcher from that checkout. It verifies source ancestry, uses the actual checked-out commit for build identity, and installs the diagnostic binary in a fresh directory.

```powershell
Set-Location 'C:\BlenderDev\blender-t15-20261202_215757'
git fetch --no-tags origin refs/heads/audit/stable01-rc2-native-preflight
if ($LASTEXITCODE -ne 0) { throw 'Audit branch fetch failed' }
git switch --detach FETCH_HEAD
if ($LASTEXITCODE -ne 0) { throw 'Audit checkout failed' }
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\doc\sculpt_extended\tests\Run-RC2-Float-Trace.ps1
```

The launcher uses the two original ordinary/protected Full Direct fixtures and verifies their SHA256. Use `-Campaign` to point to a relocated RC2 shadow campaign directory containing `campaign.json` and its cell folders. The default root and build directory are `C:\BlenderDev` and `C:\BlenderDev\build-t15-20261202_215951`; both have launcher parameters.

## Continue from the native evidence

The next full diagnostic build and both native trace runs are pending. The managed session could compile the changed translation unit in scratch, but it denied access to the workstation Git checkout and returned `0xC0000022` when starting Blender.

Collect `C:\BlenderDev\RC2_FLOAT_<timestamp>\native\float_trace_review.json`, both fixture `stdout.log` files, the D4 sidecars and the build identity. Compare the third commit first. Check that the ordinary and protected records cover the expected 11 and 6 unresolved interior sites and that the trace summary reports zero untested entries. Review any `REPLAY_MISMATCH` before using its search results. The replay verifies composition, object-space displacement and final position against native bits before searching within eight float steps per axis around each candidate center. A bounded miss leaves representability unresolved. Any exact candidate remains diagnostic until checked against native reconstruction and the existing protection and publication gates.
