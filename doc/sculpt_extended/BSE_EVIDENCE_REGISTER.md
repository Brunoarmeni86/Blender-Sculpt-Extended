# BSE evidence register
Read BSE_RESUME.md and BSE_SYMBOL_REGISTER.md first.
| Reference | Evidence | Limitation |
|---|---|---|
| 8eda89227bc3 | Axis/coincident residual implementation | native pending |
| 83b3146ba705 | full residual and coupled Low solver | native pending |
| ef0be9876ca73d24fa7095eae109bed5062d27a9 | stack probe checkpoint | native pending |
| Actions 49837362764 | static diagnostic contracts reported PASS | not native proof |
| FIX10 | isolated CUDA cubin/zstd generation reported PASS | not full build |
| FIX11 | full build/install/smoke requested | result unknown |
| 361abc4c6c830cef81088fc4953ddbbe53566430 -> ef0be9876ca73d24fa7095eae109bed5062d27a9 | GitHub compare: 695 commits, 275 file records, zero behind | donor delta, not upstream |
| 47c849fdd201a34e7e7fabe2ec4213c28f8a8c17 | recovered historical feature audit | historical source evidence |
| Actions 48905122213 / artifact 16585242093 | historical inventory 136 references, as reported by historical audit | artifact not independently reopened |
Native probe entry: doc/sculpt_extended/tests/run_sub_corr02_low03_native.py --b43-stack-probe. Require complete UID census, published=0, independent geometry/ownership validation. Record actual commands, fixture hashes, executable hash, logs and PASS/FAIL/NOT RUN for every new run. Source declaration inventory is preliminary, not a call graph. Preserve existing resume rather than overwrite historical information.
