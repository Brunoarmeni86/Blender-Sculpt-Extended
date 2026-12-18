# REDO-CORR01 — Native L6 Undo/Redo audit (A1–A3.7)
Date: 2026-12-18. Status: P0 OPEN; static audit, no native fix.
Audited binary source: 8e2f731d12ba987ea5a4b04366c22f829d0455db.
Fixture: LionSculpt, sculpt/top level 6, 28,094 grids, 30,594,366 samples.

## Evidence (operator-provided VERIFY02D logs and BASE report)
BASE with R08 disabled fails workload equality at REDO (bc2_w03_commit_workload.py:121).
COMMIT_3 positions hash 17743138578493059553; REDO 6531355946762323186.
Both layer hashes 6418003798070166483. This does not quantify geometric error or establish exact Undo restoration.
BASE and V01 logs both show four commit publications, 12 dirty grids per commit, then CCG_SWAP_CLEAN persistent_synced=1 for Undo and Redo, 16 allocated pages retained, four nodes, refresh=0, raw_nodes=0. Undo boundary PRESERVE with unchanged level, weights and active layer.
Undo/Redo action times BASE 261.015/2.493 ms; V01 257.440/2.759 ms.
V01 reaches runner traceback; exact V01 geometry hashes not supplied here. V02 log ends after fourth commit publication; Undo/Redo outcome not established by that log.
R08 V01/V02 shadow remains non-authoritative; no cache HIT or comparison in supplied D trace. BASE reproduction establishes R08 activation is not necessary for the defect. F5 retention paused pending correctness.

## Static source findings
All references below are to source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc at the audited source commit.
- A1/A2 (3138–3322): lower-level native deferred coordinate swap differs from top-level persistent paired path. Commit precedes paired preparation; layer is reacquired. Paired admission requires matching frame/topology, sculpt==top, and layer_position_buffers_match_payload. BKE_sculpt_update_object_for_edit precedes outgoing coordinate capture. Nonpaired persistent refresh invalidates the pairing flag.
- A3.1/A3.2 (1470–1661): GridPositionExchange validates extents and unique grid indices, decodes incoming coordinates, captures outgoing bytes and compresses alternate before publication. Exchange validates bound pointer/count, copies incoming bytes and swaps encoded buffers. No floating-point geometric calculation in compressed exchange. No proof of complete coverage or outgoing finite check in this function.
- A3.3 (2753–3102): persistent payload swap stages indices, presence, incoming samples, outgoing bytes and allocations before coordinate exchange. Then publishes layer samples/presence and swaps storage. Paired route invalidates weight hot delta cache and returns without refresh. Nonpaired route retains rollback state through refresh; recovery may require display rebuild.
- A3.4 (3102–3137, 451, 3242, 3320): frame matches level, active index, layer identity/order/strength/visibility; topology check separate. Pairing flag defaults true and is set false after persistent refresh. No explicit revision or global surface equivalence witness in these checks.
- A3.5 (save_common_data, 5399–5457): persistent snapshot admission requires appropriate layer path, top-level CCG and clean coordinates/masks/hidden. Clean flags alone are not a numerical equivalence proof.
- A3.6 (4908–5012): fill_node_data_grids takes node.grids, captures layer displacement/presence and then CCG positions using same index list. store_positions_grids gathers directly from CCG positions. No explicit neighbor expansion in these functions; caller coverage remains open.
- A3.7 (PositionUndoStorage, 744–1100; push_end_ex, 5920 onward): validates per-node extents and consistent layer format, transfers nodes, compresses indices/positions/layer separately, retains native node on allocation/length failure, releases original only after complete encoded ownership, publishes compression_ready with release ordering. Exact-size decode used. Codec implementation and completion wait still require audit; no runtime bitwise codec qualification claimed.

## Open hypotheses, not established causes
P0: coordinate changes before outgoing capture (including edit update), changes outside captured grids, stitching, post-exchange updates, stale pairing witness, master/display divergence.
P1: codec round-trip or storage issue. Structural index mismatch less likely from inspected paths.
A regional swap is reversible only if the outgoing state is captured correctly and all other coordinates remain unchanged. Hash mismatch alone cannot distinguish numerical drift from substantive geometry error.

## Next steps
A3.8: audit stroke node selection, neighbor expansion, stitching, commit publication and CCG reconstruction; inspect workload snapshot and Undo/Redo call sequence.
A3.9: opt-in diagnostic, compare global and inside/outside-region fingerprints at post-commit, Undo entry, after commit/edit update, prepare, exchange and after depsgraph update; verify encoded round trip. Quantify changed grids, samples, maximum/RMS coordinate error and nonfinite values. Avoid permanent dense copies; bounded diagnostics only.
FIX01: choose correction only after localization; preserve sparse ownership, atomicity, native arithmetic and fast regional restore where valid. Do not relax equality or force global rebuild to hide failure.
Validate L4/L6, BASE/V01/V02, Undo/Redo, reentry and level transitions. No qualification or merge until gates pass.
