# Cumulative progress — 2026-11-30

Branch: experiment/polypaint-compute-performance-v01

## Published changes
- FIX03 9a3fbd7e99f2: checked unified ID allocation in HR/L0 brush path.
- FIX04a 2b839e935a27: categorical RC1 quad overlay.
- FIX04b 326cf66c2c58: shared legacy quad display mapping.
- FIX04c1 d75a5fea05d2: conservative cell selection.
- FIX04c2 576c13498fef: independent dense quad footprint writer.
- b5ee1497982d: writer reference tests; CI aggregate success, run 46443093026.
- FIX04c3 9fd5c98e27a0: swept coverage independent of protection.
- FIX04c4 b6476dcb00d0: staged per-cell mask and hide protection.
- FIX04c5a d36659ba29ab: conservative legacy import.
- 7855a54dac68: dedicated protection/import/sweep tests; CI aggregate success, run 46456771788.
- FIX04c5b e701d4886297: persistence contract and ownership audit.
- FIX04c5c 273b3726f5fa: explicit mixed legacy region summaries.

## CI evidence
https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46443093026
https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46456771788
Latest C5c status at recording: [{"context":"Polypaint reference / summary","state":"pending","target_url":"https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46462026541"}].
Aggregate status is not individual log verification. No full native Blender build or runtime validation established by these checks.

## Next gates
C5d unified read accessor; C5e persistent DNA and complete lifecycle (copy/free/read/write/remap/versioning); C5f native brush integration; pick/gestures; smooth; hide/extract; undo; L0–L7 validation.
One authoritative domain per grid; preserve mixed legacy samples until explicit conversion. Avoid permanent duplicate masters. Current C1–C5c primitives are experimental, not native brush integration. Audit display fallback and compile before native milestone.

## CI strategy
Reference Linux/Windows and sanitizers each commit; selective module compilation at integration milestones where feasible; cumulative native build and smoke tests before manual artistic tests. Port to 5.4 after stabilization.
