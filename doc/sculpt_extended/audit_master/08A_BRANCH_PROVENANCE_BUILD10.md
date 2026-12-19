# 08A — Branch provenance and BUILD10
2026-12-19. Directly verified branch heads:
main 39ab83c5a01bc2b065090d57b424a3f81be2ac4f
stable/stable01-next 61f75664c6f5a0e493cdeabbb27dc3dc2771c34d
stable/stable01 e5dd279c41d2d2f93c95365754392c7e75179b95
stable/opt-stable01 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d
fix/sub-corr01-bc-preflight cfc184f1df255f436af2e3bcde490dd35d1dac19
fix/undo-meta01-a08-candidate b047856ba911d9fdad8fdf7db2d8df8efc969d0a
fix/symfinal02-production-admission de0da9f36a8a68a067a609e984de1f025a1113c6
audit/port54-00 1aa5143e3ef9ff5dabbae60896b10f9c7cc6167d
audit/bc2-w03-e2-runner 5a683fb390d49a36b4613c16ea017d501b203926
fix/subdiv-perf06-convergence 5c9b97cb872ee7568a9d8f1bb2e4ec6d6ad4b0d8
migration/54-source-v30b3 27fad3eb1a93943c3b54594b765b98ba4ec21152
Direct latest PORT54_DELTA01_BUILD10_HANDOFF_20261219.md commit1aa5143e3ef9: original donor361abc4c6c830cef81088fc4953ddbbe53566430, BUILD10 ahead1043 behind0 per prior compare, capped300 files; no exhaustive diff. Historical target cb2693cfa64ec17e028002694d11d864c3442bce verify actual upstream before patch. Engineering register at8039ac4abf7767c2b75a2dc19d04285f6100a100. BUILD10 reported native build/install/smoke PASS, four RNA startup errors, binary SHA missing. T02 expected15 ON of17 controls, TOPOLOGY_V03 and BASE_PHASE_V03 OFF, BASE_CACHE_MB_V03=0, COMPACT=1. This supersedes any assumption all17 active; preserve mechanisms, not blindly activate. Provisional L5 A00 8.107s vs A07 33.816s (~4.17x), peak working3873 vs4625MiB, ten legacy layers; final archives pending. Not stock comparison. Do not disturb ongoing local tests. No donor replacement, merge or source edits. Next 08B exact blob comparison of core consumers across pinned branches, then dependency register; reuse DELTA01 D01–08 rather than duplicate audit.