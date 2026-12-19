# AUDIT04B.3 — Compact Geometry and Avoid Duplicate
2026-12-19. Direct source at 9cb538916151f50f1bc98ca985ce2c40664fb042, source/blender/draw/intern/draw_pbvh.cc blob b1cf4a7afe5ccdf5caf6506347a93ff44a2e6e6d lines 3300–3557.
- Mesh Position+Normal request only, explicit compact flag. Partition generation change retires compact entries and halo on draw thread.
- BLENDER_SCULPT_V4_COMPACT_AVOID_DUPLICATE read once; at entry creation prefer legacy if local vertex count >= corner count OR both legacy position/normal VBOs already exist for node. Never evict legacy VBOs needed by other passes. This is admission, not universal prevention of later duplication.
- Reject empty vertex list and any sharp face. Layout dirty, pointer identity/count changes retire entry; independent owners prevent mixing per-corner and compact VBOs.
- Separate compact/fallback masks and position/normal/index dirty masks. Compact IBO rebuilt only when dirty, position float3 and normal short4 allocated per local vertex; CPU fills parallel per node, GPU_vertbuf_use on draw thread. Normal generation updated after upload call. Fallback batches use legacy route.
- Trace estimates exclude IBO and fallback nodes; no total VRAM or driver completion claim. Ideal attribute payload 20 bytes/local vertex (12+8), versus 20 bytes/corner if equivalent formats; actual savings require measured topology, GPU allocation and coexistence accounting.
Next recover BC2 brush convergence report and release defaults, ANG01, Undo compression. No native edits/tests.
