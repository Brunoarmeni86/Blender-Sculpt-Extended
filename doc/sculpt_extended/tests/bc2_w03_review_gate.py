"""Conservative review gate; never authorizes production promotion."""
import math
REQUIRED=("source_build_identity","native_route_witness","geometry_parity","protected_channels","undo_redo","save_reopen","negative_domain_controls","ownership","memory_measurement")
def review(evidence,timing,memory,*,minimum_speedup=1.05,max_memory_growth_pct=5.0):
    missing=[k for k in REQUIRED if evidence.get(k) is not True]
    reasons=[]
    if missing: reasons.append("missing evidence: "+", ".join(missing))
    for name,stats in (("timing",timing),("memory",memory)):
        if stats.get("status")!="DESCRIPTIVE_ONLY":
            reasons.append(name+" incomplete")
    speed=timing.get("median_speedup")
    reduction=memory.get("median_reduction_pct")
    if not isinstance(speed,(int,float)) or not math.isfinite(speed) or speed<minimum_speedup:
        reasons.append("speedup below provisional threshold")
    if not isinstance(reduction,(int,float)) or not math.isfinite(reduction) or reduction < -max_memory_growth_pct:
        reasons.append("memory regression or unavailable measurement")
    return {"status":"BLOCKED" if reasons else "ELIGIBLE_FOR_MANUAL_REVIEW",
            "reasons":reasons,"thresholds":{"minimum_speedup":minimum_speedup,"max_memory_growth_pct":max_memory_growth_pct},
            "qualification":False,"production_promotion":False}
