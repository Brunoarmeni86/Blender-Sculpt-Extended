# Face Sets quad-domain integration audit — P0

Companion to UNIFIED_MULTIRES_FACESETS_REQUIREMENTS.md and EXTENDED_AUDIT_COORDINATION.md. Reviewed SHA 0363837b0851bcc3dcc6d2f1b92a889c93bb0508. User previously reported triangle rather than quad selection and ineffective Smooth Face Set.

Evidence: draw/intern/draw_pbvh.cc 1220–1320: V18 preview is env-gated, retained-level-only, flat-layout-only; assigns identical colors to four quad vertices, but reads legacy sample master. Other paths can still use per-point colors. brushes/draw_face_sets.cc 114–155 explicitly retains V17 point master in V18B6b, not quad migration. Reference quad math/adjacency/edit/sweep tests passed historically; native integration not established.

Requirement: one categorical ID per logical quad cell on quad-based Multires surfaces, independent of GPU triangulation. At L0 use native polygon domain, including genuine triangles/ngons without pretending they are quads. At higher levels use CCG logical cells; preserve fine IDs across level switches. Same resolver for display, brush/swept selection, gestures, pick, smooth, hide, extract and undo. Audit actual storage and all callers before choosing migration or compatible adapter; no destructive conversion. Explicit mixed-region projection policy and versioned persistence if storage changes. Preserve working Hide and profile flat layout GPU cost.

Tests: both triangles of each logical quad have identical displayed ID and pick result; paint/gesture never writes half a quad; adjacency across CCG seams; smooth operates on logical region boundaries; L0/L1/L3/L5/L7 and mixed levels; genuine triangular/ngon base faces; hidden/protected samples; extract boundary and undo/redo; save/reopen; both diagonal orientations; native build and runtime. Do not equate reference tests or preview with complete fix.

Status: static integration gap confirmed; no functional patch or native test in this commit.
