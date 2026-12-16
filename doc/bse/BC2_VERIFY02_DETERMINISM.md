# BC2 VERIFY02 — Grid Owner determinism
Source build: 28ef5e143feaba111a67edddfe31a4f4127f59a8. Fixture: TEMPLATE, L3 to L4. Local Windows reports dated 2026-12-17.

## Evidence
VERIFY02B_20261217_003119: cumulative flags, five processes per mode. Unique coordinate/normal hashes: OFF 4/4; V01 5/5; V02 5/5; V03 5/5; V04 5/5; V05 4/4; V06 1/1; DEFAULT 1/1. All 40 passed; one topology hash per mode; source integrity true.
VERIFY02C_20261217_003332: ten processes per mode.

| Mode | Passed | Unique coordinates | Unique normals | Unique topology |
|---|---:|---:|---:|---:|
| OFF | 10 | 9 | 9 | 1 |
| OFF_V06 | 10 | 1 | 1 | 1 |
| V05 | 10 | 6 | 6 | 1 |
| V05_V06 | 10 | 1 | 1 | 1 |
| DEFAULT_NO_V06 | 10 | 7 | 7 | 1 |
| DEFAULT | 10 | 1 | 1 | 1 |

All C modes have one unique before-coordinate hash per mode; source integrity true. B/C summaries independently reread from uploaded ZIPs. Earlier reported campaigns: VERIFY01CD 25/25, VERIFY02A 9/9; cumulative reported 134/134. These are runner passes, not production certification.

## Interpretation and decisions
V06 flag is empirically necessary and sufficient for observed repeatability in the tested C configurations. This does not prove a race, internal kernel activation, correctness on arbitrary meshes, or cross-thread determinism. Keep all default optimizations enabled and preserve OFF as a diagnostic reference. Do not make V06 mandatory until qualification.

## Next gates
- VERIFY02D: OFF, OFF_V06, DEFAULT_NO_V06, DEFAULT; Blender thread limits 1, 2, 4, 8, auto; five repetitions each (100 processes). Capture effective thread settings where observable, environment, build hash, raw coordinates/normals/connectivity, source integrity, logs; compare within and across thread limits.
- Audit V06 ownership, shared samples, write order, synchronization, fallback, V07 interactions and actual activation.
- Compare binary buffers and ULP/residuals; extend to real meshes and multilayer fixtures.
- Audit OpenSubdiv patch-table rebuilds and topology-keyed reuse.
- Qualify correction rebase High/Axis/Low, alias-free ownership, atomic publication, rollback, persistence and Undo/Redo.
- Carry validated findings into Blender 5.4 porting notes.

No native source changes or new CI/native executions in this documentation commit. Raw ZIPs remain local; this document records their summary evidence.
