# BUILD10 memory audit — A04–A06

Source pin: `86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d`. Documentation only; no native changes or new build. Continuation of BUILD10_MEMORY_AUDIT_A03_OPENSUBDIV_20261220.md.

## Findings and limits
- A03-D: spare evaluator slot is per Subdiv, not a process-wide bound. Shape Key transaction restores old scalar before global retirement; callback exception safety and actual concurrent evaluator counts remain runtime qualification items.
- A04: ReaderCensus diagnostic limits 256 readers and 4,194,304 logical keys (32 MiB on x64, excluding capacity and overhead). Retirement executes destruction outside census mutex. Census is opt-in; verify effective environment. Displacement preparation uses RAII; ordinary free callback deletes data. No demonstrated leak.
- A05: OpenSubdiv main buffers have explicit destruction; exact CPU controls capacity remains open. Smooth/Detail L0 registries own independent evaluators, erased at CCG destruction. Frame cache bounded by configured slots; adaptive budget is not a process memory cap. Optional multi-cache budget is computed once; do not promote it. Check actual combined capacity, invalidation and release under pressure.
- A06.1: SubdivCCG destructor retires witness, resets ABS coordinator, clears L0 registries, frees Subdiv, then owned cage. A06.2: paint.cc frees PBVH, adjacency and session; CCG ownership belongs to evaluated MeshRuntime, not SculptSession. PBVH retirement alone does not destroy CCG.
- A06.3 (new direct GitHub read): pbvh.cc lines 815–818 Tree destructor calls pixels_free(this); remaining member destruction needs header inspection. Lines 897 onward Tree::clear_changes explicitly retains vector capacity for sparse change journals; distinguish retained capacity from live logical entries. No proof of unbounded growth. Inspect append sites and maximum entries between flushes, draw cache ownership and pixels_free implementation.
- A10: lockfree allocator statistics report current and peak accounted memory; test bpy.ops.wm.memory_statistics() in background, compare with Windows Private Bytes and Working Set. External allocations may be unaccounted.

## Decisions and next steps
Keep BUILD10 defaults unchanged. Do not force CCG destruction on Sculpt exit or shrink hot vectors without evidence. Continue A06.3 PBVH members/pixels/draw and journal bounds, A07 frame/limit samples, A08 Undo/MemFile, A09 evaluated MeshRuntime generations, A10 runtime balance. MEM-STRESS03 results not inspected in this update. MEM-STRESS04 proposed with native counters, regional/global comparison and separate guarded allocator diagnostic. No leak diagnosis or release certification yet. BUILD11 decision deferred until evidence.
