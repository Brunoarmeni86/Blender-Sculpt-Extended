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
Audit and design only. No source implementation, compilation or qualification claimed. No merge to main.
