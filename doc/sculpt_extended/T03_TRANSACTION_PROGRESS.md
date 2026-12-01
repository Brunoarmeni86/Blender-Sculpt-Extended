# T03 transaction checkpoint

- 5cd83fbeea57: defer reset output changes.
- 9af19cbd1a33: L0 descriptor and identity validation.
- f5139292c5fd: defer L0 remap until native corner preflight.
- a72a4a66a1b6: extract companion read-only preflight.
- b6033521398e: reuse validated companion map; public entry still validates independently.

These are incremental changes, not a complete atomic transaction. Next: stage L0 deltas and identity attributes without publication, coordinate with HR ownership transfer, then add rejection/failure tests. Schema-1 remap and native quad writes remain gated. Recent reference CI and native compilation have not been verified. Existing push workflow remains configured. Audit native compilation before enabling new paths.

## E6–E9 checkpoint

- E6 `625d92666849`: read-only displacement preflight; reference run 46531741541 7/7.
- E7: existing writer validation inspected; native runtime unverified.
- E8 `2030b58d5b48`: identity companion preflight.
- L0 audit `2b52b0505382`: reject incompatible layer descriptors before publication; reference run 46536516432 7/7.
- E9 `ff7bb86f2598`: stage nonidentity binding with RAII; run 46540324507 pending at checkpoint. Identity binding path and dedicated regression tests remain open.
- No native Blender build or runtime validation; T03 atomicity not established. T04–T08 remain open.


### E12b–E12c: legacy policy and identity contract

- b920a6092814: shared legacy remap policy, eight compile-time combinations.
- 52b7cf9807e9: native coordinator uses the shared policy without changing semantics.
- b29fec5bbd87: seven reference cases exercise the actual corner identity lookup, including duplicate stored IDs, ambiguous live copies, unknown IDs and invalid inputs.
- Ambiguous live copies are counted, not assigned arbitrarily; the native coordinator excludes all copies from retention.
- Baseline b5cc1460d571: workflow 46546230134, seven jobs successful. New commits require fresh CI verification. Native build/runtime and atomic publication proof remain open.
