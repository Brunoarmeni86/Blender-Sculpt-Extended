# TASK CODEX — BlenderDev deep disk audit and recovery plan
Date: 2026-12-05
Branch: audit/t1539-recovery-screening
Reference: 8e8e0bfaa22e1b04dc80e479490cec20b42f8722
Read first:
- doc/sculpt_extended/BLENDERDEV_CLEANUP_RETENTION_AUDIT17_20261205.md
- doc/sculpt_extended/BLENDERDEV_AUDIT17_LIVE_INVENTORY_20261205.md

## Objective
Inventory all of C:\BlenderDev and quantify the maximum recoverable disk space. The previous report recorded 48.42 GiB free and reused a historical 3.31 GiB candidate estimate; it did not measure the major build/install trees. Do not repeat a policy-only report. Produce actual per-path measurements. Audit is read-only: do not delete, move, prune, reset, change permissions, stop processes, or execute cleanup without separate explicit approval.

## A — Complete measured inventory
Enumerate every first-level directory and file, including hidden/system entries. Recursively measure logical file bytes and counts without following reparse points or junctions, record inaccessible paths and errors rather than silently ignoring them. Record allocated size where reliably available, distinguish hardlink duplicates by volume/file identity where supported, never count overlapping parent/child candidates twice. Record absolute path, category, creation/last-write metadata, volume, file count, logical GiB, allocated GiB or unknown, completeness. Sort by size descending. For large directories break down immediate children and dominant extensions (.obj, .pdb, .ipdb, .iobj, .lib, .dll, .exe, .blend, .raw, .mrgeo, archives, caches). Do not hash every build intermediate; hash plausible duplicate groups selected by size and identity. Report real free space at start/end, no speculative recovered bytes.

## B — Build, install, and repository provenance
For each CMake build locate CMakeCache.txt and record CMAKE_HOME_DIRECTORY, CMAKE_INSTALL_PREFIX, CMAKE_GENERATOR and build configuration; identify source path, source HEAD where available, whether it belongs to a current worktree or ongoing job, and whether reproducible. Identify each install by blender.exe version/build hash, using existing build manifests or safe headless version query only when necessary; no GUI launches. Record installed binary hash when useful. Cross-reference active jobs and Git worktrees. Inventory repositories without changing them: branch/HEAD, unpushed or untracked work, stash, worktree registration and remotes. Protect any uncertain or unique working state. Do not treat timestamps alone as evidence of obsolescence. Check processes and open-file/lock evidence where possible; a snapshot with no processes does not prove a directory is safe to remove. Protect shared dependencies/SDKs, LFS, Git metadata and source trees.

## C — Mandatory protections
- **Mandatory shared dependency:** `C:\BlenderDev\blender\lib\windows_x64` (and the parent paths, source/repository metadata, junction targets and dependencies required to retain it). The 2026-12-05 19:40 build configure log explicitly resolves Ceres, absl and Eigen here. Do not remove the parent `C:\BlenderDev\blender` as an obsolete clone; no partial cleanup inside this dependency tree. Verify any proposed cleanup outside it for indirect dependencies.
- C:\BlenderDev\blender-t15-20261202_215757 and C:\BlenderDev\build-t15-20261202_215951
- C:\BlenderDev\PP08_L7_FIXTURE.blend and all original fixtures
- C:\BlenderDev\install-physics-v16 and C:\BlenderDev\install-t153-audit04-20261204_102616
- Current AUDIT17 build/test/install artifacts, prior known-good comparison build, T153.9D3-FIX01/FIX02 evidence, AUDIT04 225912 evidence, and T12_Build_20261205_180137_495 report.
- Any additional live, unique or uncertain repository, worktree, build dependency, or baseline identified by the audit.
Never use wildcard deletion, git clean/reset/prune, or destructive recursion. Do not remove individual intermediates from active build. If protected paths changed, expand protection rather than assume old list is complete.

## D — Candidate classification and actionable recovery
Classify exact non-overlapping paths:
1. READY_FOR_APPROVAL_NOW: independently retired/generated or verified duplicate content, no current source/build/test dependency, no unique evidence, backup/reproduction proven. Do not wait for AUDIT17 solely due to age if these gates pass.
2. VERIFY_FIRST: likely removable but missing archive CRC/content/hash proof, provenance, dependency or lock check.
3. AFTER_AUDIT17: prior comparison installs/builds and evidence needed for native/performance validation.
4. KEEP: protected/active/unique.
5. UNKNOWN: incomplete or inaccessible; no deletion approval.

For old archives verify test/CRC plus coverage of relevant extracted evidence; retain manifests, logs, fingerprints, timings, crash reports, hashes and one reproducible source of evidence. For retired build outputs ensure source/SDKs and reproduction instructions exist, no unpublished work, no active use. For duplicate installations compare identities and retain needed runtime data; do not assume same exe means entire install identical. Quantify each category in GiB with lower/upper estimates where allocated bytes uncertain, confidence and evidence. Include proposed top 10 exact-path candidates, what is lost, how to recreate, why safe, and verification required. No deletion until explicit user approval of exact paths.

## E — Deliverables
Save local detailed CSV/JSON inventory and concise Markdown report; publish the Markdown report and compact CSV/JSON summaries to the same GitHub branch under doc/sculpt_extended/ (avoid uploading giant file lists, machine credentials or personal data). Suggested names: BLENDERDEV_AUDIT17_DEEP_INVENTORY_20261205.md, BLENDERDEV_AUDIT17_DEEP_CANDIDATES_20261205.csv. Include run timestamp, coverage/errors, per-tree sizes, category totals, free space, and report SHA. Preserve current build source pin; publish documentation only and do not checkout or alter the active source/build during compilation. Use a separate safe Git working context if needed. If local access fails, report exact limitation instead of inventing inventory. Finish with a prioritized approval list, not a deletion command.
