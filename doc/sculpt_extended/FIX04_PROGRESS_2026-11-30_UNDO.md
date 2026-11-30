# FIX04 progress — 2026-11-30

Reference CI: refinement 46469725248 and checked exchange/transpose 46480870499 each 7/7 jobs successful. Latest logs confirm PP01 on Linux/Windows and FACESETS_V18_CHECKED_EXCHANGE_PASS and FACESETS_V18_QUAD_TRANSPOSE_PASS on both platforms and all three sanitizers.

Persistence: a86ce6259c4f retains bounded opaque integer payloads; e858fbeaf97b and 15fc068aae63 add remap descriptor validation; f5edc6b73211 moves descriptor preflight before L0 remap. These are native source changes, not native runtime validation. Full remap atomicity remains open.

Reference: c74baf317013, 580a625df060, 2e825ca85a49 implement and test categorical transpose. Native CCG orientation proof and hookup remain open. 324750e65578 and 85ee2ab52b84 implement/test checked sparse exchange. 71a3c09f0e61 adds exact ordered binding comparison; CI not yet verified here.

Next: binding tests, native Undo ownership and descriptor exchange audit, level changes, then native quad operators and FIX05–FIX12. No full Blender build or artistic validation performed. Keep native quad writes disabled until lifecycle support is complete.

## Native Undo follow-up

566a5c6511e9 adds ordered binding tests. bf650d5ff853 rejects nonlegacy native L0 descriptors. 572534633537 validates saved descriptors before exchange. 086c4d2e5eed captures ordered modifier corner IDs and accounts for their memory. Legacy absent binding is accepted only while unchanged. Verify transition during first master creation and correspondence with current mesh; native quad writes remain disabled.

CI status at update (reference only):

- 71a3c09f0e61: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46484130837
- 566a5c6511e9: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46484292861
- bf650d5ff853: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46484617922
- 572534633537: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46489414102
- 086c4d2e5eed: pending https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46489869471

Next: post-exchange budget policy, native quad lifecycle and cumulative audit. No native build or runtime verification yet.

## C5e7d4a checkpoint

Latest implementation commit: a5182d2afadf891092cdbee3c8e6588d0a2bbdd0. Sparse snapshot extension recomputes retained ID payload from saved descriptors before applying the existing 512 MiB capture cap. This is not a global memory cap; restoration of committed edits must not be refused solely due to capture budget. Existing exchange updates payload accounting. Repeated scans, whole-master memory policy and native quad support remain open.

Updated reference CI status:
- 086c4d2e5eed: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46489869471
- a5182d2afadf: success https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46490289573

Resume from C5e7d4b: audit snapshot extension cost and accounting, then C5e7d5 native quad lifecycle and C5e7e cumulative audit. Verify legacy-to-bound transition and current mesh identity before enabling native quad writes. FIX05–FIX12 remain pending; full native build and runtime/artistic tests not performed.
