# A08.2 — S02 retained topology lifecycle
Base ef0be9876ca73d24fa7095eae109bed5062d27a9.
MOD_multires.cc:88,182: modifier runtime owns one topology-only descriptor; freed with runtime.
1296–1340: cache admitted only ordinary CPU CCG, no correction stages, feature enabled. Noneligible requests free retained descriptor and shared CPU active descriptor. Hit requires empty active slot and matching retained topology/settings; allocation failure falls back.
1987–2013: retention only after successful CCG build, replaces prior entry, resets live limit sample payload. Existing logs HIT/INVALIDATE/STORE/DECLINE and ASSETS REUSE/NOT_REUSED.
subdiv.cc:258–318: CPU evaluator and prepared assets required; base faces <=4096, total refiner vertices <=65536, FVar channels <=4, patch count <=65536, control indices <=1048576, local points <=65536. These are not byte-accurate total memory bounds. Lion observed base 7024 polygons suggests possible refiner_budget refusal; actual refiner input must be measured.
## Candidate
Separate retention eligibility from consumption eligibility, retaining immutable topology-only assets across a temporary non-CPU-CCG request if owner/runtime identity, topology/settings and bounded memory permit. Never feed retained CPU descriptor to mesh/render/deform or corrected path without independent qualification. Inspect runtime transfer/free and sample cache keys first. Do not simply raise limits.
## Tests
Record refusal reason, runtime identity, actual refiner counts, bytes and timings. Compare eligible small fixture and Lion; mode cycles, topology edits, modifier setting changes, corrected layers, undo/reopen and memory stress. Require independent geometry/payload equivalence and no stale evaluator/displacement alias. Existing logger reports DECLINE without reason at caller. No functional patch or native validation yet.
