# FIX04 progress — 2026-11-30

Reference CI: refinement 46469725248 and checked exchange/transpose 46480870499 each 7/7 jobs successful. Latest logs confirm PP01 on Linux/Windows and FACESETS_V18_CHECKED_EXCHANGE_PASS and FACESETS_V18_QUAD_TRANSPOSE_PASS on both platforms and all three sanitizers.

Persistence: a86ce6259c4f retains bounded opaque integer payloads; e858fbeaf97b and 15fc068aae63 add remap descriptor validation; f5edc6b73211 moves descriptor preflight before L0 remap. These are native source changes, not native runtime validation. Full remap atomicity remains open.

Reference: c74baf317013, 580a625df060, 2e825ca85a49 implement and test categorical transpose. Native CCG orientation proof and hookup remain open. 324750e65578 and 85ee2ab52b84 implement/test checked sparse exchange. 71a3c09f0e61 adds exact ordered binding comparison; CI not yet verified here.

Next: binding tests, native Undo ownership and descriptor exchange audit, level changes, then native quad operators and FIX05–FIX12. No full Blender build or artistic validation performed. Keep native quad writes disabled until lifecycle support is complete.
