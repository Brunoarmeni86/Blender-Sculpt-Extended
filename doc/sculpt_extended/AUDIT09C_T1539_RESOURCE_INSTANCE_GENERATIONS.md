# AUDIT09-C — Resource instance generations

First native diagnostic increment. CCG instance identifiers are process-local, monotonic and non-wrapping. The existing PBVH and session witnesses carry independently observed CCG identities. A diagnostic fingerprint refuses an expired CCG before reading its data and emits a separate VIEW_GENERATIONS record when the lifetime probe is enabled. The native execution contract remains responsible for serialization and allocation lifetime. A weak observer is not a pin, and these identifiers do not authorize reuse of persistent payloads.

Standalone tests cover address reuse, destruction, retirement, exhaustion and concurrent unique generation allocation (1024 instances, eight threads).

Still open: original Mesh/Modifier-owned persistent storage/layout/content/evaluator generations across view retirement, external edits, all native writers, Undo/MemFile and reload; shared owners; mandatory depsgraph eviction and admission; native lifecycle validation. Keep global baseline, R4 and E3 disabled. No native PASS claimed.
