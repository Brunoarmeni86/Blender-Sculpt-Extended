# PERF54 memory audit — M04
Donor f31c49406887e183cd534bbc4db211cbd1bdc2b4 (5.2.3 RNA-FIX01). BUILD10 remains frozen. Experimental work here before selective 5.4 port.
## M03 measured baseline
Background LionSculpt L7, 7024 base faces, 10 layers, nine visible. Private bytes are committed process memory, not physical RAM.
| Profile | Peak private bytes | Stable private bytes | File bytes |
|---|---:|---:|---:|
| Original |22481584128|22431457280|5920650567|
| Hidden |22477938688|22429777920|5920650336|
| L1 |18906173440|18905853952|5920650349|
| Empty |6727892992|6725820416|965674527|
| Consolidated |7287021568|7237861376|1532824533|
Infrastructure runs 50797611977 (7 successful profiles, consolidation poll failed), 50800490587 (Object Mode passed, Undo checkpoint refused), 50801362796 (FIX04 both consolidation profiles PASS). Native bake retained one hidden layer. Original SHA256 unchanged. Preparation peak 33381642240 bytes, elapsed 262151 ms. No numerical surface equivalence or Undo/Redo round-trip certification yet. Deletion changes geometry; consolidation changes editability. These are diagnostic variants, not proposed optimizations.
## M04 gates
A: inventory allocation owners and lifetimes; B: persistent vs transient; C: original/evaluated copies; D: hidden layer materialization; E: dense/sparse representations; F: quantitative attribution with non-overlapping accounting; G: select changes only after measured evidence.
Measure logical size, allocated capacity, shared ownership and allocator overhead separately; avoid counting shared buffers twice. Capture load, level transition, visibility, commit, undo and save/reopen. Compare process private bytes and working set, report unattributed residual. Preserve native checks, layer identity, numerical surfaces, Undo/Redo and original files. All local operational files under C:\BSE-Release. No algorithm changes yet.

## M04-A — source census, first pass (2026-12-21)
Inspected exact experimental donor sources, no functional changes.
- DNA_modifier_types.h:1238ff: MultiresSculptLayer owns MDisps directory, per-grid displacement payloads, base_deltas, residual_stage and axis_stage. Layer visibility and UID are metadata; legacy UID zero is not unique.
- MOD_multires.cc:154–171: copy_data clears destination, generic shallow struct copy, discards borrowed list links, then calls multires_layers::copy. Copy flag is available, but this call does not select a reduced layer copy based on it.
- MOD_multires.cc:188–198: free_data retires runtime Subdiv readers before clearing layer owners; separately owned evaluated CCG is not covered by that barrier.
- multires_sculpt_layers.cc:5892–5968: copy_measured_payload uses MEM_dupalloc; copy_layer allocates a fresh directory and duplicates base, residual, axis, high displacement and hidden payloads where present. Existing omit_high/omit_corrections/retained_corners options are not evidence that normal evaluated copies use them.
- multires_sculpt_layers.cc:5970–6013: detached Undo clone and user duplicate use copy_layer; user duplicate assigns new UID. Do not weaken independence.
- MOD_multires.cc:1101–1154: blend_read eagerly reads all present layer arrays and per-grid displacement arrays regardless of visibility or active sculpt level. Lines 1163ff explicitly preserve float bits and reject unconditional legacy zero-grid compaction as unproven.
### Existing instrumentation
MOD_multires.cc:110–150 AUDIT14_MODIFIER_COPY reports descriptors, layer_base, layer_disp, layer_hidden, color, facesets, copy flag and elapsed time. Gate native_lifetime_probe_enabled() must be inspected before running. This counter does not separately account for residual/axis arrays. multires_sculpt_layers.cc:6022–6029 gates copy trace on BOTH T1539_AUDIT11_FIXTURE=1 and BLENDER_MULTIRES_LAYER_COPY_TRACE_AUDIT17=1; inspect fixture side effects before enabling. sculpt_cold_v01::Scope also exists.
### Next M04-B
Inspect diagnostic gates and fixture mutations; reuse safe existing instrumentation on disposable copies with RNA-FIX01 executable. Record original/evaluated copy count, bytes, lifetimes and phase markers; distinguish cumulative copied bytes from simultaneously live allocations. Measure against M03 baseline. No attribution of the entire 14.63 GiB difference to copies yet. No ownership changes before reader/writer census and regression tests (Undo/Redo, Separate/Join, save/reopen, layer visibility and strength, geometry comparison).
Owner scope: maximize practical improvements within current architecture on 5.2.3; full virtual geometry/out-of-core redesign deferred. Preserve BUILD10 and exact numerical semantics; no lossy compression. Retain compact reports and original benchmark fixture before removing generated large test copies.
