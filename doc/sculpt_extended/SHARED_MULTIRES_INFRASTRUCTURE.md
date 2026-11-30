# Shared Multires infrastructure

Status: design contract, not implemented. Baseline f4d4faa09336.

## Shared contracts
- Stable topology identity: ordered corner binding plus cyclic predecessor/successor and face size. Identity alone does not prove orientation.
- Orientation resolver: unchanged, reversed, incompatible; require unique identities and verified neighborhoods. Reversal exchanges local CCG axes for categorical cells. Vector displacement requires its own basis transform; never reuse categorical transform blindly.
- Domain adapters: L0 polygons, CCG points, CCG cells; explicit schema and retained level. No implicit conversion or destructive downsampling. Mixed categorical regions remain explicit.
- Transactions: validate all participating payloads and budget, stage changes, publish together, invalidate caches only on success. Failure preserves prior payload and binding.
- Sparse undo: exact descriptors and ordered identity, bounded capture, committed restoration independent of new capture budget.
- Dirty regions: track geometry, categorical data, color, mask and visibility independently; coalesce updates; flush before consumers.
- Versioned persistence: unknown payloads remain opaque and non-writable; no silent downgrade.

## Consumers
Face Sets first; Polypaint and Mask reuse identity, transactions and dirty regions without changing interpolation semantics. Sculpt Layers and microdisplacement require vector/scalar-specific transforms. Baking may reuse read-only level/domain views and dirty-region generations; no dependency on editor UI.

## Integration gates
1. Pure orientation classifier and exhaustive reference cases.
2. Native CCG mapping proof, including reversed winding and genuine triangles/ngons.
3. Stage topology remap across all companion layers before mutation; preserve legacy behavior until validated.
4. Quad writer, display, pick, smooth, gestures, hide, extract and undo use one resolver.
5. Native compile and runtime tests at L0/L1/L3/L5/L7; save/reopen, protection, mixed levels, undo/redo.
6. Profile memory and latency; only then enable opt-in native writer, followed by cumulative regression audit.

Do not expand scope into baking or displacement implementation until current Face Sets gates pass. Reference CI is not native Blender validation.
