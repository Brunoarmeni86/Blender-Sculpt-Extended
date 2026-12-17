# EXTREME / XPERF — Watershed research memo
2026-12-17. Research only; no implementation or merge. Continue existing WAT01 Adaptive LOD and WAT02 Multigrid research; reconcile historical EXTERNAL01–20 and XPERF virtual/storage work before implementation.
## Evidence
Source audit: https://github.com/Brunoarmeni86/Learning-Creative-Engine/blob/research/lce-intelligence-atlas/docs/research/EXT_DEEP02_LEON01A_SOURCE_AUDIT02.md
Watershed world.py blob 79260421200bba1d7ba69a3c7e568e1f6ede8955; uplift.comp b2816a4980768e31a59f42f8f365691d4e50fb7c; wear.comp c9cfde06d03347d631f893bddba436fb8357ff18; crag.comp d9dbea5ebd645a0cb7508ab3064fb5ab1337a510; surface.vert b8b5afc04691b67c5f74e0b51ee9081819468151. Source https://github.com/Leonxlnx/watershed/tree/main/src . Static inspection only; no common pinned revision, license unresolved.
## Candidate register
W05 nested domains: C terrain/D volumes. Heightfield not general mesh; investigate sparse regional fields and PBVH/CCG compatibility.
W06 GPU field operator composition: C independent implementation. Ping-pong textures, barriers, explicit release; evaluate CUDA/native backend, resource budgets and existing ownership. No learned sequencing in BSE.
W07 structure-conditioned detail: C. Gradient-oriented anisotropic detail, exposure masks; investigate curvature/tangent frames, multires continuity and layer preservation.
W08 local causal transformations: C procedural/D physical. Eight-neighbor slope weighting, empirical abrasion/deposition; no proven mass conservation. Compare existing physical brushes; require stability, contact, conservation where applicable.
W09 anisotropic structural fields: C. Voronoi/noise/bedding; not fracture mechanics. Potential surface detailing.
W10 predictive adaptive detail: C. WAT01 related: 64x64 tiles, 15 camera samples, neighbor relaxation, edge snapping, instancing. Not equivalent to sculpt multires; do not alter master topology or identities. Evaluate virtual display/streaming only initially, seams, picking, undo, mask, layers and Face Sets.
W11 dependency-aware cache: C. WAT02 relationship to be verified, not assumed. Hash and length checks, mipmaps, regional bounds; draft dependency may be missing, non-atomic writes. Evaluate canonical keys, atomic publication, invalidation and RAM/VRAM/storage residency.
## Adaptability rubric
A direct after clearance; B adapter; C independent principle; D architecture extension; E theory only. All feasibility provisional until BSE source comparison. No copying without license clearance. LCE owns creative intent, semantic scheduling and learned skills; Extreme owns geometric capability and exposes validated contracts only. Future research on Leon repositories should update this memo or dated successors and cross-link LCE without duplicating implementation details.
