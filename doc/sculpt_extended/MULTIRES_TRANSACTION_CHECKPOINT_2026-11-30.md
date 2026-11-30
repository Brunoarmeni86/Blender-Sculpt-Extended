# Multires shared infrastructure — checkpoint 2026-11-30

## Published implementation
- e21984dd19c1: local corner orientation classifier.
- 7d18a7a89761: cyclic polygon validation; quadratic duplicate check.
- 81a7b0fa31b4: shared point/cell domain adapter.
- dcf7c2173f95: reference domain tests.
- bffe6a13a75b / 6e4f9b6c836a: staging lifecycle, checked arithmetic and reference tests.
- 76f0f82532ef: conservative native local orientation classification; reversed mapping remains rejected.
- ff57bbc1bf29: defer cache invalidation until descriptor validation.
- ca23aa641c91: descriptor allocation arithmetic preflight (not a physical memory guarantee).
- 6d1946cdba37: preallocate companion grid descriptors before transferring payload ownership; allocator fatal-OOM policy unchanged.

## Verification
Runs 46497644501 and 46498994228: 7/7 jobs each, Linux and Windows reference plus address, thread and undefined sanitizers and service jobs. These are earlier baseline runs, not proof of the new infrastructure. Recent commit workflow lookup returned no PR-triggered runs; push-run status remains unknown. No native Blender build or interactive validation established for these changes.

## T03 audit
remap_after_topology_edit calls base_remap_after_topology_edit before corner identity and native displacement validation. A later refusal can leave L0 modified. base_deltas_remap already stages all cage delta payloads before replacing originals; split preparation from publication and coordinate with companion grid staging. Output reset bitset is cleared prematurely. Vertex/corner identity attributes, high-water mark, native base displacement, serialized binding and cache changes must be included in the transaction boundary. Avoid assuming that attribute writers or allocation cannot fail. Keep schema-1 remap and native quad writes disabled until orientation and persistence are proven.

## Next steps
T03: staged L0 and corner transaction, refusal leaves payloads and outputs unchanged; add failure-injection and identity/empty topology tests. T04: sparse undo integration. T05: dirty regions. T06: prove native CCG orientation including displacement basis and distinguish coarse edge boundaries from radial seams. T07: gated native quad writer and L0-to-HR categorical consistency. T08: cumulative reference and native build/runtime audit.

Open user-facing issues: triangle artifacts, L0-to-HR Face Sets consistency, Hide/Extract, Box/Lasso/Line projection, pending visibility/geometry, first Mask stroke and large brush performance. No claim that these are fixed. FIX05–FIX12 remain pending.
