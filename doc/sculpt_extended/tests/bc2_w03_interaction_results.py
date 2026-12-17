"""Fail-closed interaction receipt aggregation; no automatic qualification."""
from bc2_w03_interaction_plan import plan,schedule
from bc2_w03_statistics import describe
from collections import defaultdict

def aggregate(receipts):
    expected={(r["domain"],r["case"],r["repeat"]):r for r in schedule(plan())}
    seen={}
    errors=[]
    for r in receipts:
        key=(r.get("domain"),r.get("case"),r.get("repeat"))
        if key not in expected or key in seen:
            errors.append({"identity":key,"error":"unexpected or duplicate receipt"})
            continue
        if r.get("flags")!=expected[key]["flags"]:
            errors.append({"identity":key,"error":"flag mismatch"})
            continue
        seen[key]=r
    groups=defaultdict(list)
    for key in expected:
        groups[key[:2]].append(seen.get(key))
    rows=[]
    for (domain,case),records in groups.items():
        valid=[r for r in records if r is not None and r.get("status")=="REVIEW_REQUIRED" and r.get("native_route_witness") is True and r.get("geometry_parity") is True]
        timing=None
        if len(valid)==len(records):
            try: timing=describe([r["elapsed_s"] for r in valid])
            except (ValueError,TypeError,KeyError): pass
        rows.append(dict(domain=domain,case=case,expected=len(records),received=sum(r is not None for r in records),valid=len(valid),timing=timing,status="REVIEW_REQUIRED" if timing and timing["minimum"]>0 else "INCOMPLETE"))
    return dict(rows=rows,errors=errors,expected=len(expected),received=len(seen),qualification=False,production_promotion=False,status="REVIEW_REQUIRED" if not errors and all(r["status"]=="REVIEW_REQUIRED" for r in rows) else "INCOMPLETE")
