# TABLE02–03 native qualification and S08 decision — 2026-12-10

## Source, CI and evidence

- Source `d05450607cd3d45127ea03df5d5835e98a68423d`, verified remote head at campaign start. Destination `audit/stable01-rc2-native-preflight`. The checkpoint commit is documentation only and follows the executable's source commit.
- [RC2 Q07 standalone CI 48504308135](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/48504308135) passed for the exact source SHA. The local Q09 standalone suite passed 39 tests and the F20 runner self-test passed.
- Visual Studio 2022 x64/MSVC v143, `Release` target `INSTALL`. The independent installation and startup passed. `blender.exe` reports build hash `d05450607cd3`, SHA-256 `5db2e65982f3163763389df699e3cd1fa43526cca8bf623d722a0892688fd33d`.
- `Run-RC2-Float-Trace.ps1 -ResidualIOOnly -ExpectedCommit d05450607cd3d45127ea03df5d5835e98a68423d` returned 0 and `launch.json` recorded `io_pass`. Local evidence archive `STABLE01_TABLE02-03_d054506_20261210.zip` was verified by reading all 1,015 ZIP entries. SHA-256 `573d0bc2051771be7339d7e47ab66bbc29606714ac94f378fe5fe4d4cf1e9300`.

## Native scope and results

Both families passed all nine live variants, including repeats, and both D/E regional reviews were `EXACT`. Each G family covered all 102 F observations in cases 0, 1, 3 and 4 (27, 25, 25 and 25). Each observation compared all 93,636 positions to the independent native scalar map and recorded 56,644 captured, reused and fully re-evaluated interior samples with zero mismatches. Across the two families that is 204 receipts, 19,101,744 position-slot observations per traversal, and 11,555,376 fully verified hits. Counts include repeated observations of the fixture. The three private candidate arrays matched bitwise. Normals and stitched positions matched bitwise between separately reconstructed fields using the existing native normal kernel and copied adjacency.

The audit scanned 380 control and reopen logs across both families and found no G receipts. All eight G cases saved and reopened independently, with complete clean-rebuild evidence, clean/cleared journals and unchanged companion bytes. All eight G carry packets matched the corresponding A cases byte for byte. All eight materialized G channel snapshots (four before save and four in the separate reopen) matched A, covering Mask, Visibility, Polypaint and Face Sets. Against the previous `b3ee57bda9f5` run, all 16 corresponding A–F reports passed again, all 64 carry packets and all 64 materialized channel snapshots matched byte for byte.

| Fixture | Capture median | Warm replay median | Every-hit verification median | Paired median saving | Warm replay faster |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ordinary | 5.374 ms | 4.059 ms | 228.151 ms | 1.790 ms | 102/102 |
| Materialized | 5.702 ms | 4.080 ms | 229.936 ms | 2.089 ms | 101/102 |

The timings cover the private tile passes. Verification excludes the subsequent private normal reconstruction. G report SHA-256 values are `c4a6f7be544ba9689e795e1ab9f17da8811bc2d46d18a7b46b103f6d65e5c78c` (ordinary) and `959c1c34625c47e5d4b00b958033829cd9b23ad978c863de2b0d8ba90ed0b65c` (materialized).

## Decision

Close macroblock 1 and retain S08 as an explicit diagnostic on disposable fixtures. The measured saving is for warm replay on the same numeric evaluator and layout. Cross-generation reuse would require a separately qualified identity and lifetime across displacement bindings, evaluator and topology transitions. Keep the existing corrected-fixture retention refusal, independent scalar oracles, and final depsgraph synchronization. Release defaults retain the current path. Real Sculpt strokes, the operational writer and Sculpt Undo remain outside this campaign's evidence.

Continue with TABLE04–06 on the cumulative source and run the existing 19-cell RC1B and 12-cell XPERF campaigns against the historical `e3cddefaa7d8` evidence. Keep historical reconstruction and protected fallback differences visible as release gates.
