# BlenderDev cleanup and retention policy — AUDIT17, 2026-12-05

This is a documentation-only cleanup handoff, not permission to delete by wildcard. The current native build/test campaign must not be interrupted. Previous local audit (reported 2026-12-05) identified an approximately 3.31 GiB conservative cleanup set, but the removal attempt returned Access denied on PP05_OFF.log. No partial deletion was reported; last reported free space was 45.12 GiB. Re-inventory before acting; these are prior reported measurements, not live disk verification from GitHub.

## Protected — do not remove or modify while compiling

- **Mandatory shared dependency:** `C:\BlenderDev\blender\lib\windows_x64` (and the parent paths, source/repository metadata, junction targets and dependencies required to retain it). The 2026-12-05 19:40 build configure log explicitly resolves Ceres, absl and Eigen here. Do not remove the parent `C:\BlenderDev\blender` as an obsolete clone; no partial cleanup inside this dependency tree. Verify any proposed cleanup outside it for indirect dependencies.
- C:\BlenderDev\blender-t15-20261202_215757 (active source; build pinned to 71127259e436849bca6ae32fbfa028bef51bdbbf or explicitly selected successor).
- C:\BlenderDev\build-t15-20261202_215951 (active incremental CMake/MSVC build, dependencies and generated intermediates included).
- C:\BlenderDev\PP08_L7_FIXTURE.blend and other original fixtures; never remove input or current run.
- C:\BlenderDev\install-physics-v16 and C:\BlenderDev\install-t153-audit04-20261204_102616 (previous working/validated installations); preserve a known-good comparison binary until AUDIT17 native and performance gates pass.
- T153.9D3-FIX01 and FIX02 validation/fixture evidence, AUDIT04 225912 archive/campaign, current T153_AUDIT11_BUILD_AND_TEST_* campaign(s) for AUDIT17, T12_Build_20261205_180137_495 report and subsequent build logs.
- Git repositories/worktrees, .git, local branches, stash, untracked work, shared SDK/lib/LFS dependencies, active tools. No blanket git clean/reset/prune, no wildcard deletion of build*, install*, T153*, PP*, or archives.

## Conservative candidates from previous inventory

| Candidate | Previously estimated recovery | Gate |
|---|---:|---|
| C:\BlenderDev\T153_AUDIT04_RAW_20261203_215351 | 2.83 GiB | Verify corresponding archive opens, CRC/test succeeds, contents cover RAW evidence; retain archive and useful report/manifest/hash |
| C:\BlenderDev\T153_AUDIT04_CAMPAIGN_20261203_215351 | ~0.23 GiB | Verify corresponding archived copy and required reports; not the protected 225912 campaign |
| Old PP/SCP extracted test folders with intact local ZIP copies | ~0.25 GiB | Re-enumerate exact names, validate archives and no current dependency; no deletion by prefix |
| Total | ~3.31 GiB | Estimates only; no removal claimed |

Previously reported local helper: cleanup_blenderdev_safe.ps1 in the 2026-12-04 Codex workspace. Review its current contents and dry-run candidate list against the protection rules before using -Execute. Do not retry access denied with force, ACL modifications, process termination or elevation without resolving file ownership/locks and obtaining approval.

## Next cleanup wave (after native validation)

Inventory sizes and last-write timestamps; classify all old build/install trees and diagnostics. Verify CMake home directory, running processes, Git worktree list, branch/upstream divergence, stash, untracked files, and links/reparse points before any removal. Old failed builds, duplicate extracted campaigns, generated objects/PDBs of retired builds, crash dumps and duplicate archives are candidates only after provenance, backup/hash verification and explicit path approval. Preserve one known-good prior install plus comparison test reports. Archive compact logs, manifests, timing, commit SHA, binary hash, crash reports, and reproducible test configuration before discarding bulky generated BLEND/RAW intermediates. Keep originals and unique evidence. Shared dependencies and active build caches remain protected. Do not double-count hardlinks or follow junctions out of root.

Output a dry-run inventory with path, bytes, category, reason, archive/hash proof, protection status and estimated recovery, then execute only explicitly approved paths. Recheck protections immediately before each deletion and record actual recovered bytes/errors. No current live local filesystem access from this chat; no delete performed here.
