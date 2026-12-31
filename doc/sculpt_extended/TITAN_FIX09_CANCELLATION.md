# TITAN FIX09 — cancellable multipass
Baseline ac012ce61960a32f1065918693b98d56212f8c16. BUILD10 and FIX08 binaries remain immutable.
## Source audit
object_bake.cc: multiresbake_multipass_exec calls RE_multires_bake_passes synchronously, then publishes generated images and inserts nodes. The invoke callback opens a properties dialog, not a modal bake job.
multires_bake.cc: multiresbake_test_break checks stop and G.is_break; fusion admission rejects stop/progress/update pointers in several paths. Simply adding a stop pointer disables qualified fusion and does not make the main event loop responsive.
## Implementation gates
1. Separate main-thread preflight, evaluated cage and layer snapshot acquisition, worker-owned geometry rendering, and main-thread publication. Explicit lifetime ownership of every pass pointer, image, mesh, depsgraph dependency and snapshot until worker join.
2. Use native WM job lifecycle and worker status. No RNA, context, node or Main mutation from worker. Prevent concurrent edits and job overlap; cancellation must join before cleanup.
3. Stage new images and existing-image updates independently; existing targets must remain untouched until successful commit. On cancellation discard staging and do not insert nodes. Polypaint must not silently claim transactional behavior.
4. Keep synchronous API compatibility. Do not admit asynchronous fusion until ownership and cancellation checks are independently qualified. Report fallback and performance impact explicitly.
5. Verify progress, actual ESC during running job, cancellation before and during each pass, shutdown, no residual images/nodes, existing-target preservation, successful retry, native numeric equivalence and performance.
## Status
FIX09-A: capture extraction 89c8dbf31ee843b92f39fde09c577474577e89e6; compilation 53004103221 and regression 53006448663 passed.
FIX09-B: c34ee5b81dc71738040145747245bd54d3de034a adds opt-in Experimental Cancellable Job. One generated geometry map only, no existing targets, nodes or Polypaint; foreground window required. Source preparation remains synchronous and may refuse unsupported detached sources (including ordinary borrowed L0 cages). The native WM job receives a fresh render descriptor and detached geometry, progress/stop pointers, and exclusively owned new image targets. Only the WM completed callback publishes; failure or cancellation discards unpublished targets. Popup operator finishes at enqueue; this is not bake completion. Use native job progress cancellation. The default synchronous path and fusion remain unchanged. No async fusion.
Qualification pending: compile, native GUI success/cancel including late cancel and close, no residue, retry, numerical readback and timing. ESC behavior and interface exclusion are not certified. No merge to main.

## FIX09-E/F qualification checkpoint (2026-12-31)

Executable source: `57164299d0893e30e6023f3180c2da5081a09178`.
Compile run 53018241100: PASS. Cumulative run 53019451468: PASS. Shutdown run 53020876746: PASS, exit code 0, active job observed before normal quit. Six synchronous cases passed; eight UDIM hashes match FIX08; single normal-map async output matches synchronous reference; ESC cancellation leaves no new images; retry matches reference. Simulated ESC now follows native GHOST break signaling. BUILD10 binary remains protected.

Release candidate only: asynchronous mode remains restricted to one geometry map, new images, no node insertion or color pass. Multi-map async, actual AMD rendering, portable package verification and exhaustive leak testing are not certified. Preserve native baking optimizations and synchronous fallback. Do not publish until package checks pass. Keep JSON/text evidence and protected BUILD10; defer cleanup until release verification.


## FIX09-E/F qualification checkpoint (2026-12-31)

Candidate source `57164299d0893e30e6023f3180c2da5081a09178`, compile run 53018241100. FIX09-E run 53019451468 and FIX09-F run 53020876746 passed: six synchronous cases, eight unchanged UDIM hashes, single normal-map asynchronous numerical equivalence, simulated Escape cancellation with zero residual images, successful retry, graceful quit requested during an observed 2048px job and process exit code zero. BUILD10 and candidate executable hashes unchanged. This is a bounded screening result, not general multipass/UDIM asynchronous certification or a leak audit. Keep experimental asynchronous restrictions and default synchronous path. Preserve BUILD10; no release publication until portable package verification. AMD hardware rendering remains unverified.
