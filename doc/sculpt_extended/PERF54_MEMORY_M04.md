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
