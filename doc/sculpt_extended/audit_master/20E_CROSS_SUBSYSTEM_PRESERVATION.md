# 20E — Cross-subsystem preservation and qualification register
Pinned donor 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d; inspected migration e92c1207f4a3dfd49e1b397915401acff05e0923. M05 C04 2a4b0c85b93e8a0087bcc0306bb5fe8e803074eb where explicitly sampled. These are historical pins, not claims about latest migration HEAD or upstream merge base.

## Cycles correction to prior coverage
20C/D establish actual native source differences, beyond the design-only Cycles experiment. Donor pointiness retires vert_normal and edge_accum before output allocation; sync tags bake target changes; BakeManager refreshes kernel object/primitive offsets during baking; geometry BVH task count prepass and value captures remove the documented shared counter race. Device MNEE accessor change and Python thread state sync signature differences require ancestry and API review, not blind copying. No measured memory or speed benefit, no native test certification. Recover original commits and test reports before promotion. Validate target switching same frame, primitive offsets after geometry changes, multi-object bake, pointiness parity and peak memory, parallel BVH progress and cancellation, multi-device capability. Keep Python thread-state compatibility.

## Dependency order
1. DNA/RNA and persistent identity, master-write invalidation, CustomData, modifier read/write and copy.
2. Separate/Symmetrize/reshape ownership and failure rollback; no transfer from borrowed or partial graph.
3. Undo/MemFile/metadata/compression and save/reopen; restore plus subsequent stroke.
4. Subdivision/CCG/OpenSubdiv, regional normals and PBVH dirty queues.
5. GPU offsets, tracked bytes, backend lifetime, draw buffers and Object Mode; no physical VRAM claim.
6. Face Sets/Mask/Polypaint/brushes; test sharp/hidden, symmetry, legacy and mixed layers.
7. Shape Key/animation/Draw Transport: identical central files do not establish integration parity.
8. Bake/Cycles and mapping, then deferred BAKEMASTER; M05 scope freeze remains.
9. Full fork ancestry, build, licenses, test recovery and independent handover.

## Limits
19A–H and 20A–D are bounded source probes, not complete tree diff. Missing sculpt_mask.cc and BKE_pbvh.hh paths need directory discovery. Equal blobs establish exact file identity only. Literal flags may be renamed or overridden by startup; no default admission inferred. Line counts are not feature coverage. No source or workflow modifications. No new native runs dispatched. Tag census remains blocked.