# T13 runner architecture — hardening design
2026-12-02. Reviewed pinned runner/probe at 60f0827c26e1f7e325b9d8facce91f9f36e35f0f. Original runner remains unchanged and blocked by AMSI. Microsoft submission reported by workstation user; verdict pending. No alternate execution path or security bypass is provided.

## Source findings
- run_t13_checkpoint.ps1 duplicates process launch and environment handling already present in start_pp10_interactive.ps1. Reopen reads arbitrary properties from flags.json into the process environment; future configuration must use a typed, explicit allowlist, not replay arbitrary log fields.
- The accepted binary SHA256 and checkout HEAD are pinned, but script/fixture hashes are recorded from current inputs instead of independently pinned. Original dense probe and pp10_vm_probe.cs used by suites 09/10 are absent from the outer manifest. The override probe for Persistence is distinct.
- No explicit campaign deadline; report overwrite is non-atomic; inherited process state is not fully described; failure records do not distinguish not-run, timed-out, blocked, failed, and incomplete.
- v17_dense_mask_probe.py mixes scene setup, operation execution, assertions, export, fresh-process compare and report formatting. Summary equality is not full native displacement/reconstruction evidence.

## Target contract, not executable launcher
1. Immutable reviewed test plan: suite identifiers, trusted source revision, exact binary SHA256, fixture SHA256, launcher, original probe, persistence probe, campaign runner and auxiliary source hashes. Require hashes obtained independently of the files being validated. Explicitly record any approved override. No unknown executable inputs.
2. Typed per-suite config: declared names and value domains; distinguish static flags from derived output paths. Log environment observations, never treat report data as instructions. Reject unexpected keys and invalid types. Keep inherited OS requirements explicit.
3. One reviewed process lifecycle component: start, timeout, cancellation, exit code, stdout/stderr, process identity; no automatic retry after security blocks. This design does not implement a replacement launcher. Integrate only after security review.
4. Atomic run manifest with initial NOT_RUN, RUNNING, PASS, FAIL, BLOCKED, TIMEOUT, INCOMPLETE; terminal complete flag does not imply acceptance. Preserve independent suite outcomes and immutable run ID.
5. Native probes emit raw structured observations. Separate validation recomputes comparison results from original snapshots, does not trust a PASS marker alone, and reports missing evidence separately.
6. Persistence gates: exact protected channel summaries; native displacement/cage fingerprints; actual new view/rebuild route; numeric coordinate comparison (sample order/layout, bit differences, nonfinite count, max and RMS). Do not mark native/release acceptance on summary-only agreement.
7. Verification: synthetic unit tests, real existing T12 artifact compatibility, controlled failures, then reviewed native runner and full same-binary campaign. Do not execute blocked script until resolved.

## First implementation
tests/t13_offline_evidence.py provides pure offline validation of summary fields and provenance roles plus 11 synthetic unittest methods. It does not launch programs, modify environment or replace the original runner. Snapshot schema is provisional until validated against actual native output. Its provenance function checks supplied independently trusted hashes; no trusted full role manifest has been established yet, and auxiliary dependency pinning remains to add. Native displacement, numeric surface and reconstruction route explicitly remain NOT_VERIFIED. No new native PASS claimed.
