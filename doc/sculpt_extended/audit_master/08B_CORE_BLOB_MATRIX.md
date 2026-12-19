# 08B — Core blob matrix
2026-12-19. Direct GitHub directory/file metadata, exact blob SHA. Columns multires.cc / multires_reshape.cc / multires_sculpt_layers.cc under source/blender/blenkernel/intern.
BUILD10 86b6f5c8fc13: 5a54d900b08208c2a680d5a273b06c880210dfe4 / 61ba14b0d5e6a70810a424b38e67358ee691a2b1 / c15b61fe966e0753743f2e39607c07a642f9ccc5
BC2 28ef5e143fea and SUB-CORR cfc184f1df25: dc71219ca9821f975de612f690862189d2edcc0c / b0fe5e98939cc6501ac1fc627949608a1c725a58 / 83ca58d13948d348924312d528690bfc03739fac
RC2 61f75664c6f5: 9259d2ad7289ff4fc41e25b31ca1504735c3ea11 / ca68babefa9bdda700d88e66a69a383ce4262f16 / b5e7ee0063f5dd01331fdb3fb9c9f0315e220351
Undo columns sculpt_undo.cc (editors/sculpt_paint/mesh) / memfile_undo.cc (editors/undo):
BUILD10: 3092910019aa8589a04523196090bedb8b2af02f / 92fd03ae924c61e42cd1e3a4fe00e1c0572dcdcf
BC2 and SYMFINAL02 de0da9f36a8a: 0dba8a74458b497c10804786764092a94271b27c / 379de9610c4f100343bd4800911972e3b19c31e9
Undo candidate b047856ba911: b25fcc168134bd29f42d134ea2d3942c06a09016 / 379de9610c4f100343bd4800911972e3b19c31e9
All five BUILD10 blobs differ from BC2. SUB-CORR three inspected BKE files identical to BC2; SYMFINAL02 two inspected Undo files identical to BC2; Undo candidate MemFile identical but Sculpt Undo differs. Equality is byte identity only, not dependency or runtime parity; divergence does not prove missing fixes or superiority. Next 08C compare symbols and actual diffs, then DNA/headers/PBVH/RNA. First batch exceeded tool-call limit; recovered via smaller directory metadata and file calls. No functional edits or native tests.