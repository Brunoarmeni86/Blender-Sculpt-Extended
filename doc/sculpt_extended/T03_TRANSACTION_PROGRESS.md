# T03 transaction checkpoint

- 5cd83fbeea57: defer reset output changes.
- 9af19cbd1a33: L0 descriptor and identity validation.
- f5139292c5fd: defer L0 remap until native corner preflight.
- a72a4a66a1b6: extract companion read-only preflight.
- b6033521398e: reuse validated companion map; public entry still validates independently.

These are incremental changes, not a complete atomic transaction. Next: stage L0 deltas and identity attributes without publication, coordinate with HR ownership transfer, then add rejection/failure tests. Schema-1 remap and native quad writes remain gated. Recent reference CI and native compilation have not been verified. Existing push workflow remains configured. Audit native compilation before enabling new paths.
