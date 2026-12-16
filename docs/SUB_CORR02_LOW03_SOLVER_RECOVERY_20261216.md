# LOW03 solver recovery — 2026-12-16

Historical Q07E4 af4f61e5099e adds MultiresBoundResidual, sparse PTEX binding and native response accumulation. Q09D3e5 69e26b667c31 independently compares the non-active stack before/after detached carry. Both commits were inspected through GitHub.

Current branch already contains MultiresBoundResidualRange, rc2_bound_residuals, rc2_force_scalar, native displacement_raw_layer_response_stable01, bind_staged_residuals, multires_rc2_other_layers_match and SECOND_STROKE_LOW_READERS. Do not duplicate these implementations. Low coefficients are applied through native geometric responses, accumulated in double; do not directly add Low to MDisps or XYZ. Historical DNA dormant comment is not proof of absence of a private evaluator.

Diagnostic CI at 482767441259 completed successfully. No new native build or compensated subdivision qualification has been performed. Production refusal remains mandatory.

Next: recover exact binding API and lifetime requirements; evaluate detached source using existing native path; qualify target-level rebase independently before any publication. Preserve corner identity, High witness bits, signed layer weights, other layers, masks, seams and rollback.
