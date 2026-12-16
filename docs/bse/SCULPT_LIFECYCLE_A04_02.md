# A04.2 — Native boundary and recovery admission
Source ef0be9876ca73d24fa7095eae109bed5062d27a9, multires.cc:12649–12725.
- multires_native_boundary_gate returns nullptr when native_batch_probe_enabled is false or object absent; otherwise returns session mutation probe. It is not evidence of a production blocking lock.
- recovery_required(Object) checks session quarantine then original mesh session UID in process registry. Registry internals still need inspection.
- recovery_admitted returns immediately on healthy state; only refusal iterates modifiers, reports errors and flushes stdout.
- native_ccg_witness_valid calls recovery_admitted before diagnostic lifetime checks. Flush implementation calls recovery_admitted again. Repeated check is real; cost and safe consolidation not established. Do not remove quarantine checks.
- Diagnostic witness is explicitly not a check/use lifetime guarantee.
## Direction
Prefer existing mechanisms and bounded reuse over architectural rewrites. Profile gate, registry and witness separately; inspect registry locking and diagnostic enable defaults. Prioritize uninstrumented outer operator, session and derived-cache teardown before optimizing inexpensive-looking checks. Preserve all rollback and publication guards.
No functional changes or native test results in this commit.
