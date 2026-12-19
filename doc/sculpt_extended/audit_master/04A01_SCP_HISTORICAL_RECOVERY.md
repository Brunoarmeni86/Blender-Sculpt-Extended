# AUDIT04A.1 — SCP historical recovery
Source: 55d549ff7bad3358642d1fce291ec0f3e84cb465, doc/sculpt_extended/SCP_V01_AUDIT_RESULTS_20261128.md; directly retrieved commit. PORT54 audit cf579abe7f82 cross-reference.
V01 factor stream; V02 direct grid spans; V03 fused Paint; V04 interior CCG Smooth; V05 generation-keyed bounded cache; V06 incremental layer evaluation; V07 regional journal.
Historical CI 46155274962 at b1d2c404a667 reported five standalone PASS markers on Windows/Linux. Not independently rerun.
512 grids x 4225 samples = 2163200 samples; synthetic 1D halo.
| Changed | Dirty | Windows full/local ms | Linux full/local ms | Journal bytes |
|---:|---:|---|---|---:|
|1|2|1.6595/0.0074|0.966822/0.003645|33800|
|8|23|1.6612/0.0838|0.965761/0.041421|388700|
|64|191|1.6615/0.6911|0.943938/0.368676|3227900|
|512|512|1.6584/1.7152|0.945691/0.932992|8652800|
Kernel only; excludes halo construction, journal capture, copying and publication. Derived-output journal is not authoritative Undo. No universal crossover.
Native interior CCG opt-in 55ab86fb13bd BLENDER_SCP_GRID_INTERIOR_V04=1; original boundary/zero-factor path retained. Native CI 46155275060 failed CMake GCC 13.3 vs 14 minimum; fix 7ebcba7eb822d407188e9729d5c4932847a13388 outcome unresolved in source.
Cross-domain recovery: historical SculptSampleRunBuilder, PP01, Mask Direct; HR Polypaint 20261115 sparse exact overlapping Undo, one-bit coverage, 32 MiB reusable scratch. Ordinary Mesh dirty journal f3dd5c1429eb excludes sparse color (bitmap). These are separate evidence tracks, not proof of unified storage.
Next: locate actual SCP implementation commits, corrected native CI, HR Polypaint/Mask integration, shared sample and region types, compare current branches. Preserve capture-before-write, seam ownership, wet paint, mask/hidden, symmetry, UV Preserve, exact ordering and dense fallback. No native edits or tests.
