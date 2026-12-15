# SYMFINAL01 NATIVE02 — remote source audit and replay tools

2026-12-15. Binary source 3723132a7eff808d0b9bb4c961329490f5f85581, binary SHA256 0bf9ef8cf89c3274bcdb665abb34b08a3b38ae2fbd8d3003923ca441d8353b0e (reported by operator, not rehashed remotely). Parent NATIVE01 f215ac8494418c4472d064e6f05322daa6d7f5c7, CI 49505092855 standalone and launcher success independently retrieved. Replay reported 172/214 ordinary, 10/24 corrected; qualification FAIL. No native replay files accessible in this session, no Windows binary or debugger available here.

## A/C: Dyntopo — confirmed observation contract

At binary source, sculpt_ops.cc:3429–3520, native BMesh probe builds a private pointer-index map and iterates live BMVerts/BMEdges/BMFaces. It reports coordinates, mask and **BM_ELEM_HIDDEN only** on the three element domains, not arbitrary BM flags. It is internal and has no Undo flag; no reindex/write to BMesh appears in the probe. The caller still invokes view_layer.update() before each capture, an independent variable. Existing NATIVE01 comparator already canonicalizes order with unique coordinates and directed face cycles. Therefore do not excuse the six mismatches as index order or transient TAG/SELECT flag differences without raw evidence. The NATIVE01 runner explicitly assigns TEMP/TMP/TMPDIR per case: ordinary/temp_<case>/sym01-bmesh-*/bm_01.json (before), bm_02.json (forward), bm_03.json (first Undo), etc. Recover these directly instead of scanning the global system TEMP.

Added symfinal01_native02_offline.py: reads the existing ordinary/results.json, corrected/summary.json and case-local snapshots/logs; compares coordinates, edge connectivity, oriented triangles, masks and each visibility domain independently; retains input SHA256 per snapshot and separates host/worker verdicts. No files are modified, no native verdict promoted. Six synthetic unit tests plus an end-to-end synthetic CLI check executed in Python 3.13: PASS. Actual mismatch remains UNRESOLVED until real JSON arrives.

## B: GUI history

ed_undo.cc:895–916 explicitly documents that background undo does not match normal interactive operation. The user's stock background reproduction is evidence against attributing all 36 failures to BSE, not a proof of interactive correctness. Added symfinal01_native02_gui.py, one disposable factory-startup GUI case per process; timer-separated real VIEW_3D context for each action and read, standard/shape/topology, Edit/Sculpt, six directions, optional explicit baseline push before forward, two Undo/Redo cycles. Hash pins executable, checks both object/context mode, geometry, oriented topology, point/edge/face channels, corner UV, color, mask, face sets and hidden flags, verifies installed scripts for protected routes. No post-forward artificial push. This is a GUI timer probe, not physical keyboard simulation; a real GUI and its runtime are untested here. Python syntax checked locally. Multires layers are not applicable to this ordinary-mesh fixture; corrected native gates remain separate. A fixture/channel failure must not be reclassified as a product defect.

## D: corrected Multires — strong stage-mismatch hypothesis

multires_detail_symmetry_preview.hh:2109–2173 creates a private CCG through BKE_subdiv_to_ccg, captures positions/normals, and retires it. At 2195–2199 it compares the live Sculpt CCG bitwise to that independent baseline. Two retirement messages are consistent with reaching both captures; they do not prove the subsequent capture lifetime checks passed. MOD_multires.cc:1744–1760 already documents the pre-PBVH vs post-PBVH normal stage distinction and uses BKE_subdiv_ccg_update_normals on an independent private reference for the Separate session oracle. The prior Separate audit records actual edge/vertex normal differences between these stages. This is direct source evidence of different comparison stages and a supported hypothesis for the current refusal, not proof of the NATIVE01 first failing branch. Reproduce with matching PDB and determine positions/normal mismatch separately. If confirmed, align the independent oracle's stage with the live Sculpt stage; preserve exact coordinate/normal comparisons and independent payload/ownership/lifetime gates, never normalize the live mesh merely to pass.

## E: corrected MemFile anchor — narrowed range

sculpt_ops.cc:3529–3536 emits logical snapshot bytes before calling ED_memfile_symmetry_anchor. memfile_undo.cc:750–775 checks opt-in env, stack, op_undo_depth (0 for anchor), global undo, capacity, active step, group/init/skip, owner/session identity, recovery and pending marks, other objects, CCG validity and dirty coords/masks/hidden. Only after admission does it call BKE_undosys_step_push_with_type (798–799); both success/failure of that writer emit BSE_SYMMETRY_UNDO_DECISION (810/817). Thus if the bytes exist but the decision receipt is absent, initial admission is the leading target, with interrupted/exceptional writer execution or missing logs still to exclude. Debugger should distinguish each condition; no guard bypass. Worker PASS is not host receipt validation.

## Gate

Changes are diagnostic Python and this record only; no C++ change, no build, no new native PASS, no merge, no CLEAN. FIX02 and integration untouched. First failing runtime branch in Dyntopo/Multires/MemFile remains unresolved. Native status stays 182/238 reported PASS, 56 FAIL. Next: run offline analyzer on NATIVE01 evidence; run GUI NEGATIVE_X on stock/fork; obtain debugger branch evidence before selecting native fixes.

## NATIVE02 B/C/E follow-up — source-proven Python Undo suppression

Pinned binary source `3723132a7eff808d0b9bb4c961329490f5f85581`:

- `source/blender/python/intern/bpy_operator_function.cc:115–147,327`: the positional Undo boolean defaults to **false** and is forwarded to WM.
- `source/blender/windowmanager/intern/wm_event_system.cc:1324,1736–1744,2031–2046`: Python calls with undo=false add one suppression depth; an OPTYPE_UNDO operator adds its own depth while executing. Automatic WM history encoding requires depth zero after return.
- `editmesh_tools.cc:12199+` and both installed protected operators declare UNDO. Their NATIVE01 history calls omitted the Python Undo argument, suppressing the ordinary WM push.
- `sculpt_ops.cc:4373–4480`: standard Sculpt Symmetrize has no OPTYPE_UNDO flag and owns its history explicitly. `sculpt_undo.cc:5923–5988,6546–6560`: Dyntopo push_end and Mesh geometry_end commit only at depth zero (except explicitly requested nested push). Default Python calls prevent that commit. Dyntopo enable/disable also use explicit native history.
- `sculpt_ops.cc:3529–3547`: snapshot probe is OPTYPE_INTERNAL, not UNDO. NATIVE01 default call puts anchor at depth 1 instead of the required 0. For the corrected terminal operator (OPTYPE_UNDO), default Python call reaches depth 2 instead of required 1. `memfile_undo.cc:750–766` rejects those depths. This is a deterministic contract defect in the old test invocation, independently of whether further admission guards would fail after correction. Do not remove the native guard.

Corrected the top-level history calls to use `("EXEC_DEFAULT", True, ...)`, including history-specific mode entry and Dyntopo enable. Masked nonhistory cases and corrected nonhistory publication retain their previous call policy. No synthetic post-operation Undo push was added. The GUI probe now explicitly enables top-level Undo and offers a suppressed-forward negative control. Existing channel, topology, mode, source and payload assertions are retained. The source contract is covered by a new AST-based CI test in the existing integration contract suite.

Affects 36 standard/protected history lanes + six Dyntopo history lanes + two corrected MemFile Undo phases (44 previously failing cases). **The invocation defect is proven in source; recovery of any case is NOT yet observed.** It does not explain the 12 other corrected failures. Re-run the exact old binary; classify any remaining failure individually. Do not infer native data restoration from a successful operator return.

Additional source evidence for the Multires stage hypothesis: paint.cc:2563–2568 calls pbvh::update_normals from sculpt_update_object; pbvh.cc:1780–1813 maps the normal-dirty nodes to faces and invokes BKE_subdiv_ccg_update_normals. This can also restitch private positions, not just normals. A full-face private pass is not equivalent to an arbitrary dirty-node subset; measure both positions and normals, use the actual stage and face set before any candidate fix. Prepared opt-in detached PRE/POST_FULL trace in commit `3840e1f928bea8d07b52caf06c6e93d2165cfe5c`; deliberately restored the native source in `766540dd5fe826c166ec9d873ad13d3d04228f13` so the working HEAD remains a test-only replay against the existing binary. Trace candidate is uncompiled, never a publication permission.

### Targeted replay

Ordinary runner: `--opmatrix --history-only` selects 42 cases. Corrected runner: `--history-only` selects prepare + publish_undo + publish_undo_fault. Both enable existing native undo debug logs and use DIAGNOSTIC_PASS/FAIL for the aggregate, never full qualification. Full campaign remains the original 214 + 24 cases without the new option. Record both script HEAD and pinned binary SHA. Only after a full successful qualification can CLEAN or integration be considered.

NATIVE02 remote state: prior diagnostics CI 49510551133 completed success. New CI must be checked at the final commit. No native Windows execution occurred here; baseline remains 182/238 reported PASS.

## NATIVE02 G — replay evidence hardening

The prior checkpoint `100859a2c5cb7e8983b235e40835d19efb4bb013` passed standalone and Windows launcher CI (run 49512176596). No native Windows run has been observed here.

- Masked shape/topology history now requires two consecutive Undo/Redo cycles, matching the standard and Dyntopo test scope; host requires explicit cycle counts. No post-forward synthetic push or mode change was added.
- Standard, masked and Dyntopo history keep their original equality predicates. The shared pure comparator emits the first differing aligned item per mismatching domain and cardinality, without ignoring index order where the existing masked test requires it. Dyntopo raw JSON snapshots remain the independent source for separating masks from visibility.
- The offline tool's optional `--compare-root` compares repeated identities against NATIVE01 and checks pinned binary hash, expected source commit, native build hash prefix, zero exit and absence of crash artifacts before counting a recovery. Unreplayed cases remain explicitly listed; never merge partial evidence into a full qualification.
- Standalone CI now includes the diagnostic helper self-tests and host cycle contract. The new CI must be checked at the final commit.
- Secondary source audit: Sculpt undo type has no context poll (sculpt_undo.cc:6648+); generic post-operator push chooses initialized native type or type from context (undo_system.cc:744+). Protected Python operators temporarily leave Sculpt and round-trip BMesh, so a correct automatic push does not by itself prove mode restoration or persistent content. Trace actual encode/decode types on existing binary before selecting a production change.

Local next step remains the targeted 42 ordinary lanes plus prepare and two corrected history phases, with `--history-only` and the existing binary hash/source pins. Use `--compare-root` on the two replay roots, preserve original files. No native C++ difference, no recompilation, no promotion of CLEAN or integration. The reported full baseline is still 182/238; no new native PASS claimed.
