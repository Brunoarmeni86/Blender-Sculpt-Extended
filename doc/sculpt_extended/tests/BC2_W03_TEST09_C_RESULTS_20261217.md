# TEST09 recovery and C screening
Prior archive analyses: BC2_NATIVE_TEST09_RECOVERY_20261217_231423.zip: 26/26 attempted, 18 completed, 8 failed (4 Mask, 4 Compact); combined A/B and recovery 60 attempted, 50 completed, 10 failed. Recovery is isolated, not shared-session continuity.

BC2_NATIVE_TEST09C_20261217_232010.zip: 50 attempted across five cycles. R01 10, R02 10, Mask four configurations 20, R06 10. All native exits zero; coordinator exits 2. R01 route witness missing; R02 observed LEGACY reason=EVALUATED_OBJECT; R06 five exact snapshot comparisons REVIEW_REQUIRED. Mask strict inversion anomaly also present in BASE. No candidate qualification.

Next: 80 isolated BASE/ON runs for R07A/B/C, R08A/B, R09/R09A/R09B, five pairs each. Preserve failures, defer normals correction. No production changes or merge. Note: 50+80=130 screening invocations, not the originally proposed 140; Mask shares a control per cycle.
