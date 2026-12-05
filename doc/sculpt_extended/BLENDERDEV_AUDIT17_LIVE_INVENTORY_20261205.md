# BlenderDev AUDIT17 live retention audit — 2026-12-05

Branch reviewed: `audit/t1539-recovery-screening`  
Policy: `doc/sculpt_extended/BLENDERDEV_CLEANUP_RETENTION_AUDIT17_20261205.md`

## Scope and safety

This is a read-only audit. No files were deleted, moved, modified, or pruned.

Protected by policy and retained:

- `blender-t15-20261202_215757`
- `build-t15-20261202_215951`
- original fixtures, including `PP08_L7_FIXTURE.blend`
- `install-physics-v16`
- `install-t153-audit04-20261204_102616`
- T153.9D3-FIX01/FIX02 evidence, AUDIT04 225912 campaign/archive, current AUDIT11/AUDIT17 campaign material
- repositories, worktrees, `.git`, stashes, untracked work, SDK/LFS/shared dependencies

## Live checks

- Local filesystem checked: `C:\BlenderDev`.
- Free space at the audit check: approximately **48.42 GiB**.
- No `blender.exe`, `cmake.exe`, `MSBuild.exe`, `ninja.exe`, `cl.exe`, or `link.exe` process was observed during the process check.
- The active build/source paths above were not targeted.
- Existing cleanup report and helper were reviewed; the helper is preview-only unless explicitly executed and contains protected-path checks.

## Ordered inventory

### Eliminable immediately

**None approved.** The policy requires archive/CRC/provenance checks before deleting any candidate, and no deletion is authorized by this report.

### Eliminable after verification

1. `T153_AUDIT04_RAW_20261203_215351` — previous estimate **2.83 GiB**. Verify the matching archive opens, CRC/tests pass, and the archive covers all unique RAW evidence; retain archive, manifests, hashes, and reports.
2. `T153_AUDIT04_CAMPAIGN_20261203_215351` — previous estimate **~0.23 GiB**. Verify the archived copy and required reports; do not confuse it with protected 225912 material.
3. Old PP/SCP extracted test folders with intact local ZIP copies — previous estimate **~0.25 GiB**. Enumerate exact paths, validate each archive, confirm no current dependency, and approve paths individually.
4. Duplicate extracted campaigns, generated objects/PDB/IPDB/IOBJ files, crash dumps, duplicate archives, and retired diagnostic logs — candidates only after exact-path, provenance, link/reparse, and archive/hash verification.

### Eliminable after AUDIT17 validation

- Old build/install trees, including retired CMake/MSVC outputs and superseded native installations.
- Large RAW/MRGeo intermediates where compact evidence, manifests, hashes, timing, commit SHA, binary hash, crash reports, and reproducible configuration are preserved.
- Old symbols and generated intermediates belonging only to retired builds.

These require AUDIT17 native and performance gates to pass and one known-good comparison installation to remain available.

### Keep

- Active source/build and all current AUDIT17 campaign outputs.
- Original fixtures and unique benchmark evidence.
- One known-good prior installation and comparison reports.
- Git repositories/worktrees, local modifications, branches, stash, untracked work, dependencies, shared SDK/lib/LFS data, and active caches.
- Archives and compact manifests/reports that are the only surviving provenance.

## Recovery estimate

The conservative candidate set from the policy is approximately **3.31 GiB**, but this is a prior estimate and was not claimed as live recovered space. The larger post-validation wave (old builds/installations, symbols, RAW/MRGeo, dumps, and duplicate campaigns) is not assigned a total until exact live paths and archive/hash proofs are recorded.

## Result

No deletion performed. Next safe action is a path-by-path dry-run that records bytes, category, reason, archive/hash proof, protection status, and exact recovery before any explicit approval.
