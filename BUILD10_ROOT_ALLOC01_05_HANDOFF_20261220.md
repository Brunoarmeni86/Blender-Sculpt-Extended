# BUILD10 memory audit — continuity checkpoint 2026-12-20

Native baseline: 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d. Documentation only; no release defaults or C++ changed. Windows LionSculpt L4, WildAnimal.005, 7024 base faces, 28094 grids, 10 layers. Fixture SHA256 68763C2980E01596F0BE35C0CEEAA99E839BC4D79240E58BFC0BAD5301218EE6.

## Preservation and release gate
Keep all 17 validated optimization mechanisms, V06 and combined V05, regional reconstruction, CPU parallelism, ABS01 shadow/fallback, existing Undo/Redo behavior. T02-A previously qualified 30/30, 528/528 exact V06, 4.21x L5/L6 versus all17-off; do not regress. BUILD10 immutable; BUILD11 only after measured benefit and correctness qualification. Port 5.4 after audit; no experimental allocator policy promoted yet.

## Evidence and progression
Local archives re-opened, CRC checked, final reports inspected on 2026-12-20. Raw archives remain local, not uploaded in this commit.
- ROOT_LIFE01_20261220_124857.zip: 5/5 reports pass, exit 0, fixture unchanged. 900 transitions; prior console analysis found stable MEM live bytes at equivalent checkpoints and plateau in extended run. Undo OFF still reproduces; single thread strongly reduces growth. Not proof of absence of external leaks.
- ROOT_ALLOC02_20261220_131035.zip: 6/6 PASS, 600 transitions, requested threads 1/2/4/8/16/auto. Prior analysis shows strong thread-count dependence; actual external worker counts not measured.
- ROOT_ALLOC03_20261220_143345.zip: B01/B03/B05 3/3 PASS. Base mesh without modifiers stable in prior analysis, guarded allocator not a remedy. Not density matched. CMake confirms WITH_OPENSUBDIV, WITH_TBB, WITH_TBB_MALLOC_PROXY ON.
- ROOT_ALLOC04_PREFLIGHT_20261220_143941.zip: oneTBB DLL versions 2022.3.0. Runtime probe and header identify allocator command/mode APIs. Upstream reference https://github.com/uxlfoundation/oneTBB.
- ROOT_ALLOC04_A_20261220_151701.zip: 3/3 PASS, 600 transitions. Global cleanup recovered 329.30/190.47 MiB in Sculpt, 158.57/180.09 MiB in Object, 381.86/402.96 MiB after deletion. Thread-only cleanup 0 MiB. Final private memory control 3554.62 vs 2974.03/2978.39 MiB. Direct cleanup costs 6.8–21.4 ms per global call; cumulative releases are not distinct bytes. Baseline timing variability prevents attributing total overhead solely to cleanup.
- ROOT_ALLOC05_20261220_152810.zip: 5 failures exit 17, missing ALLOC05_MODE; runner failure, no valid workload results.
- ROOT_ALLOC05_FIX01_20261220_153355.zip: 5/5 PASS, exit 0, fixture unchanged, 1000 transitions, no explicit cleanup. Mode ID 1, intptr_t byte limit; applied after fixture load. Worker SHA256 1A56998CF2B3DDD1131E66ED745CDB85ACD813C969E10D2FDB26500B64D96C29.

## ROOT-ALLOC05-FIX01 verified report values
Private and peak working set in MiB; time sum of two 100-transition phases, not wall time.

| Profile | Soft limit MiB | Sculpt baseline | After 100 | After 200 | Final idle | Peak WS | Operator seconds |
|---|---:|---:|---:|---:|---:|---:|---:|
| D01 | default |1164.90|3060.30|3577.93|3392.47|3554.38|87.499|
| D02 |512|1130.45|1740.72|1628.65|1557.59|2342.02|89.231|
| D03 |1024|1128.86|1575.59|1865.46|1803.24|2245.20|89.247|
| D04 |2048|1286.04|2152.37|2192.43|2079.54|2829.43|89.541|
| D05 |3072|1283.88|3012.57|3174.12|2988.66|3254.58|83.390|

D02: -1949.28 MiB (-54.48%) private after stress, +1.98% operational time. D03 best peak WS (-36.83%). Single run per profile; no statistical certification. Soft limit is allocator policy, not process memory cap. TBB retention contributes, but residual memory and exact allocation call sites remain open. No geometry bitwise qualification from this campaign; native MEM console reconciliation pending.

## Other open lanes
T02-B regional Strength/Visibility small nonaccumulating coordinate drift remains open; global control exact. MEM-STRESS03 regional vs global previously observed 5.30x median speedup; do not disable regional path as a fix. Need test allocator policy on Strength/Visibility separately. Functional audit Q00–Q08 and port54 donor inventory remain separate lanes. Existing memory audit A03–A11 documents retained.

## Next: ROOT-ALLOC06
E01: default/512/1024 MiB, >=3 fresh-process repeats each, interleave order, same fixture/hash/Undo/auto threads; report medians, range, native MEM and private/working peak, actual worker count if available.
E02: 1000 transitions per candidate, assess plateau and residual growth (<5% after plateau target).
E03: 6000 Strength/Visibility operations, compare regional default and candidate, native MEM and payload/surface fingerprints.
E04/E05: L5/L6 subdivision, preserve exact V06 and 4.21x benefit; check peak and latency under heavy workload.
E06: stroke interactive latency; E07 Undo/Redo and Save/Reopen; E08 bitwise coordinates/payload/mask/hidden; E09 selective global cleanup only at safe boundaries; E10 adaptive policy with hysteresis and pressure safeguards, opt-in first.
Additional controls: Multires without layers, density-matched mesh, stock upstream, heap tracing if residual unexplained. No hardcoded 512 MiB production default. Target <3% median performance regression and no correctness regression. Existing local executable and fixture unchanged; no rebuild required for diagnostic API calls.
