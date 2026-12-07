# PERF06 F18 — native evidence and binding refusal localization

Native archive PERF03_NATIVE_20261207_160443_427.rar, binary
ef52279406b88b7181a8cd34b88611044e214e50, SHA256
FBDA5E5E13FC1EA96A60F3E9E0A7DCD570056BBD2A24D2E3976AF7A2C601041C.
All six cells exit 2, diagnostics incomplete. All six reconstruction
reports have hard_invariants true and numeric_acceptance false.
Baseline GLOBAL C02 logs 911 implicit grids retained per commit (3 commits).
All six cells report EXACT_CAPTURED_CHANNELS in all three routes; this is
observational, not general proof C02 is safe by default.
STAGED roundtrip 43 changed samples (34 protected fixture), max ~9.32e-10;
GLOBAL and REJECT roundtrip exact. Independent oracle EXACT, not live parity.
All baseline normal plans pending=2, fully_covered=0, partial=2, outside=0.
Queue union restitch pending=2 planned=4 faces=32 samples=93636,
position_changed=normal_changed=nonfinite=0, consumed=0 authority=0.
Do not duplicate the already implemented queue union or interpret its
exactness as permission to retire the normal queue.
F06 live comparison REFUSED displacement_binding on all three commits.

F18-C splits the existing read-only matcher predicates into static refusal
reasons, retaining short-circuit order, identity comparisons and all
rejections. New optional output is null by default, used only in the
diagnostic live comparison. No dereference of stale layer or face storage;
no change in live publication authority, binding reuse or numeric policy.
Existing aggregate admission reason retained for compatibility.

F18-A: isolate C02 on/off with same F17 binary using existing pilot.
Use identical fixture parameters, --candidate-ab --keep-ccg --reconstruction
--layer-grid-audit --lifecycle --canonical-replay --canonical-oracle-perf06,
only vary --keep-implicit-zero. No default activation until signed zero,
negative weight, legacy/irregular, mixed-channel and descriptor tests.
F18-B/D: retain independent reference and existing queue union; next
localize the 43 live residuals before deciding sparse stores/retirement.
No tolerance relaxation. No native test or new binary executed here.

## F18-B1 — bounded MRGeo sample localization and CI contract repair

The F18-C standalone run 47852457205 failed at the old Python binding
contract: it still searched for the positive sampled-count equality after
F18-C changed it to an explicit negative guard. The test now requires the
count mismatch to reject with layer_count before the final successful return.
The native matcher remains unchanged.

The existing MRGeo comparator already counts boundary/interior changes.
An opt-in bounded detail list (128 records in selected A/B pilot comparisons)
now captures grid, local offset, x/y, boundary, protection, finite status,
changed axes, exact before/after float32 bits and finite distance. Omitted
counts are explicit. Save, reopen, full roundtrip and each commit are kept
separate for GLOBAL/STAGED/REJECT. The default comparison remains unchanged.
This is observation only: not a tangent-space oracle, not PTEX identity proof,
not permission to modify a live CCG sample or retire a queue. C02 remains opt-in;
its same-binary A/B and actual residual localization require the native raw
files. No new native binary is needed to analyze existing MRGeo files.
