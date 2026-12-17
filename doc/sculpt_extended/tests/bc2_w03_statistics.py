"""Descriptive statistics for matched diagnostic repetitions, not release qualification."""
import math, statistics as st
def describe(values):
    if any(not isinstance(x,(int,float)) or not math.isfinite(x) or x<0 for x in values):
        raise ValueError("invalid measurement")
    if not values: return None
    m=st.median(values)
    return dict(n=len(values),median=m,mad=st.median(abs(x-m) for x in values),minimum=min(values),maximum=max(values))
def compare(baseline,candidate,minimum=3):
    if set(baseline)!=set(candidate): raise ValueError("unmatched repetition IDs")
    ids=sorted(baseline)
    a=[baseline[i] for i in ids]; b=[candidate[i] for i in ids]
    left,right=describe(a),describe(b)
    result=dict(baseline=left,candidate=right,qualification=False,status="INCOMPLETE")
    if len(ids)<minimum or any(x<=0 for x in a+b): return result
    result.update(status="DESCRIPTIVE_ONLY",median_speedup=left["median"]/right["median"],
                  median_reduction_pct=100*(1-right["median"]/left["median"]),
                  paired_speedup=describe([x/y for x,y in zip(a,b)]))
    return result
