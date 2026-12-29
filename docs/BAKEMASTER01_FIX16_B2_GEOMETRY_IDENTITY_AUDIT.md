# FIX16-B2 — Geometry identity and revision audit

Static inspection of `source/blender/render/intern/multires_bake.cc`, 2026-12-29. No tests, builds or Actions run.

## Implemented reuse gates

The ready reference is rebuilt when the high/low reference mode, source-cage pointer, bake-level mesh pointer, subdivision evaluator pointer, bake level, top level, or source/level mesh element counts differ. Missing raster coordinates also force rebuild unless a verified compact payload is present.

These checks are constant-time and detect some invalid reuse, but **do not prove mesh content equality**.

## Outstanding invariants

- Mesh vertex positions, corner-to-vertex topology, UV attributes, and displacement data can change without altering pointer addresses or element counts.
- An evaluator can be mutated in place without changing its pointer.
- A full geometry hash computed on each reuse is O(N) and could negate the intended multipass benefit.
- The compact raster reader validates count compatibility, not a complete topology revision or an identity token for every face. Full equivalence is checked at compact production, not at every read.
- Pointer identity alone is not a lifetime token: allocation-address reuse remains possible if the cache outlives the source.

## Recommended next change (not implemented)

Prefer an explicit monotonic geometry revision or invalidation contract at the existing mutation/preparation boundaries, if a trustworthy signal is available. If no such signal exists, restrict reuse to the known immutable invocation scope, or use an opt-in one-time fingerprint with measured overhead. Do not invent a revision from pointer values, counts or timestamps.

## Qualification

MSVC compile, native tests, mesh-mutation injection, address-reuse tests, tiled and prepared paths, image parity, peak RSS and benchmark comparisons remain pending. No claim of safety or performance qualification.
