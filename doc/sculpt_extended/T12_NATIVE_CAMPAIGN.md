# T12 Native PC campaign

Run after incremental build/install of a clean matching candidate, not on a known-good older binary. Keep known-good install and original L7 fixture unchanged. One command runs isolated suites, records failures without stopping subsequent independent cases, and writes campaign.json after every suite.

```powershell
.\doc\sculpt_extended\tests\run_t12_native_campaign.ps1 -Exe "C:\BlenderDev\install-polypaint-t12\blender.exe" -Mode Full -SkipWintab
```

Add -Benchmark for the existing controlled T11 CCG A/B (5 repetitions each). Quick runs native smoke plus dense baseline. The example install path is illustrative; supply actual installed exe. No automatic checkout/build, deletion, or upload. Exact source/binary hash required.

Full includes native extract/edit/topology smoke, dense baseline, L0/Quad bridge, repeated stroke, protection/all-level roundtrip, retained protection, cell-pick, mixed five-channel history and CCG memory diagnostics. Reuses existing strict marker assertions, one process at a time. Results appear in C:\BlenderDev\T12_Native_Campaign_*; share campaign.json and failing suite logs first, not massive blend files. T11 benchmark is optional and slower; no GPU completion guarantee. Windows PowerShell parse check in CI is not runtime verification.

Still missing dedicated native T12 mutation-ledger integration, targeted invalid-mask injection (source preflight is reference-tested), exhaustive external writers and all-layer/color master lifecycle, standard Blender file matrix, manual visual/viewport tests, real GPU residency/transfer metrics. No claim that every desired group is implemented. Do not weaken existing strict gates. Preserve full logs locally for diagnosis.
