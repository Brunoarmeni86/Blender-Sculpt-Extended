# SPDX-License-Identifier: GPL-2.0-or-later
"""Standalone fail-closed B3 receipt regression (no Blender required)."""
from run_sub_corr02_low03_native import evaluate_external_seam
retained = {"states":[{"layer":0,"weight":1.0,"plain":0},{"layer":1,"weight":1.0,"plain":0}]}
def marker(layer, **updates):
    fields = dict(isolated=layer, attempted=1, solved=1, replay=1, readers=2,
                  closure=2, perturbations=6, installed=2, outside=0, scanned=1,
                  rhs_max=1e-8, external_seam=1, rounded_carrier=1, published=0)
    fields.update(updates)
    return "[SUBCORR04_EXTERNAL_SEAM] "+" ".join(f"{k}={v}" for k,v in fields.items())
def status(*lines):
    return evaluate_external_seam("\n".join(lines),retained)["status"]
good = marker(0)
assert status(good,marker(1))=="PASS"
assert status(good)=="NOT_OBSERVABLE"
assert status(good,marker(1,replay=0,outside=1))=="FAIL"
assert status(good,marker(1,attempted=0,solved=0,replay=0,readers=0,closure=0,perturbations=0,installed=0,rhs_max=0))=="NOT_EXERCISED"
for bad in (marker(1,perturbations=5), marker(1,published=1),marker(1,outside=1),
            marker(1,closure=3),marker(1,rhs_max="nan"),good,marker(2),
            marker(1)+" replay=1"):
    try: status(good,bad)
    except RuntimeError: pass
    else: raise AssertionError(bad)
print("12 receipt tests passed")

