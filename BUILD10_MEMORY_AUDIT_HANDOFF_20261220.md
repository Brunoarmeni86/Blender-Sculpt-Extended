# BUILD10 — Memory audit handoff — 2026-12-20

## Baseline and decisions
Tested executable pin: 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d. Preserve BUILD10 and BUILD09; no source changes or BUILD11 admission yet. T02-A subdivision qualification remains documented separately. Prioritize memory over bounded seam drift. Do not disable validated optimizations or promote experimental ABS01 authority. PORT54 remains a separate lane.

## Reported campaign evidence
The following results are transcribed from the session's prior report analyses; original ZIPs have not been independently rechecked during this documentation commit.
- T02-B02 FIX03 regional: L4 2,275,614 CCG samples, 4,317 changed samples, boundary only, max Euclidean delta 2.27651e-6; global control restores XYZ bitwise, mask/hidden unchanged.
- LIFE06: 30/30 exit zero; access violation messages with faulthandler ON in BUILD10 (2/5 runs), BUILD09 (5/5), official 5.2.0 (3/5). No messages OFF; absence of messages is not proof of absence of exceptions. No established BUILD10-specific regression; native exception origin open.
- DRIFT_STRESS01_20261220_102941.zip: 1,000 cycles, 12,000 operations, 8 captures, exit zero, no reported AV, mask/hidden unchanged. From cycle 10 through 1000 identical XYZ hashes at checkpoints, max delta 2.278301e-6, 4317 boundary samples, zero interior changes. Private memory ~1161 to 2854 MiB. Median strength/visibility ~82 ms. No claim of general geometric correctness or proven leak.
- MEM_STRESS02_20261220_104802.zip: 4 profiles, 20,000 operations, all reported exit zero. Private MiB baseline/end: M01 strength 1299/2106; M02 visibility 1154/1739; M03 combined 1396/2364; M04 support cache OFF 1281/2006. AUDIT03 OFF in all. Growth persists without support cache. Object mode transition does not establish a release plateau. Step-like increments ~120/240 MiB; cause unknown.

## Active local campaign
MEM-STRESS03: script run_MEM_STRESS03.ps1 under C:\BlenderDev\R08_GLOBAL_FRAME_V01. Results pending; no claim of completion.
M05 BUILD10 regional 6000 ops; M06 global 6000; M07 regional Global Undo OFF 6000; M08 BUILD09 regional 6000; M09 100 mode transitions; M10 600 s idle. GC and exit checkpoints. Global Undo OFF does not disable every Sculpt undo path. Verify route receipts and actual preferences; one run per profile is exploratory.
Fixture: T02_A04_MATRIX_L5_L6_20261219_194128\LionSculpt_L4.blend. BUILD10: install_BUILD10_OPT_STABLE_20261219_180808\blender.exe. BUILD09: install_ABS01_BUILD09_20261219_164650\blender.exe.

## Static audit at tested pin
- A01 intern/guardedalloc/MEM_guardedalloc.h: memory-in-use, blocks, peak and statistics APIs; guarded allocator via --debug-memory.
- A02 source/blender/windowmanager/intern/wm_operators.cc:3873-3893,4261: WM_OT_memory_statistics calls MEM_printmemlist_stats; Python bpy.ops.wm.memory_statistics(). Background behavior and output still need runtime verification.
- A03-A source/blender/blenkernel/intern/subdiv.cc:386-433: deletes spare CPU evaluator, deletes active CPU evaluator, releases topology, detaches displacement, deletes Subdiv; GPU destruction deferred. Presence of destructor does not prove balanced lifetime.
- A03-B source/blender/blenkernel/intern/subdiv_eval.cc:83-99,276: creates evaluator only if null in begin path; existing evaluator reused; Global Frame invalidation at begin/refine; prepared CPU assets request passed into creation.
- A03-C1 intern/opensubdiv/internal/evaluator/evaluator_capi.cc: wrapper cache create/delete pair, internal create/delete called. Internal ownership and call frequency not yet established.
- Prior C06-C09 review: regional displacement transaction retains previous evaluator, prepares new binding, restores on refusal, frees previous on success; free callback and retirement census require lifetime verification. No proven double free or leak.

## Resume sequence
A03-C2 evaluator_cache_impl.h and implementation: CPU/GPU cache ownership, bounds and call sites. A03-C3 CPU buffer allocation/destruction; A03-C4 Prepared CPU Assets. A04 displacement binding/retirement; A05 per-thread scratch; A06 CCG/PBVH; A07 Global Frame/cache; A08 Undo/MemFile; A09 depsgraph; A10 allocation balance.
After MEM-STRESS03, use matched standard allocator and --debug-memory runs with native statistics at checkpoints. Separate live allocations from Windows private commit, allocator retention and third-party allocations. Debug allocator timing is not production timing. Optional MEM-TRACE01 counters only if existing diagnostics insufficient; not implemented.
Then Commit, Undo/Redo, Save/Reopen, L5/L6 memory qualification and cumulative release decision. No source modifications in this handoff. No claim of release certification.
