"""Non-executing workload binding; environment flags alone never establish coverage."""
from pathlib import Path
from bc2_w03_interaction_plan import plan, schedule
ROOT=Path(__file__).resolve().parent
BINDINGS={
 "R01":"bc2_w03_cache_startup_workload.py",
 "R02":"bc2_w03_cache_startup_workload.py",
 "R03":"bc2_w03_mask_workload.py",
 "R04":"bc2_w03_mask_workload.py",
 "R06":"pp07b_undo_probe.py",
 "R07A":"bc2_w03_compact_workload.py",
 "R07B":"bc2_w03_compact_workload.py",
 "R07C":"bc2_w03_compact_workload.py",
 "R08A":"bc2_w03_commit_workload.py",
 "R08B":"bc2_w03_commit_workload.py",
 "R09":"bc2_w03_shapekey_workload.py",
 "R09A":"bc2_w03_shapekey_workload.py",
 "R09B":"bc2_w03_shapekey_workload.py"}
def bind():
    payload=plan()
    rows={(r["domain"],r["case"]):r for r in payload["rows"]}
    output=[]
    for run in schedule(payload):
        row=rows[run["domain"],run["case"]]
        # Baselines must exercise all domain workloads, not an empty workload.
        candidates=row["candidates"] or tuple(c for r in payload["rows"] if r["domain"]==run["domain"] for c in r["candidates"])
        scripts=sorted({BINDINGS[c] for c in candidates})
        output.append(dict(run,workloads=scripts,
            missing_scripts=[s for s in scripts if not (ROOT/s).is_file()],
            same_session_interaction_verified=False,
            stress_workload_verified=False,
            execution_allowed=False))
    return dict(source_pin=payload["source_pin"],qualification=False,runs=output)
if __name__=="__main__":
    import json
    print(json.dumps(bind(),indent=2))
