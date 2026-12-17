"""R10 interaction plan, deliberately non-executable until individual qualification."""
import argparse, itertools, json
from pathlib import Path
ROOT=Path(__file__).resolve().parent
GROUPS={
 "MULTIRES":("R01","R02","R03","R04","R06","R08A","R08B"),
 "SHAPEKEY":("R01","R02","R08A","R08B","R09","R09A","R09B"),
 "MESH":("R07A","R07B","R07C")}
def plan():
    registry=json.loads((ROOT/"bc2_w03_flag_registry.json").read_text(encoding="utf-8"))
    rows=[]
    for domain,ids in GROUPS.items():
        combinations=[("BASE",(),5)]
        combinations += [("SINGLE_"+x,(x,),3) for x in ids]
        combinations += [("PAIR_"+a+"_"+b,(a,b),3) for a,b in itertools.combinations(ids,2)]
        combinations += [("COMBINED",ids,5),("STRESS",ids,3)]
        flags=sorted({f for x in ids for f in registry["cases"][x]["flags"]})
        for name,active,repeats in combinations:
            enabled={f for x in active for f in registry["cases"][x]["flags"]}
            rows.append(dict(domain=domain,case=name,candidates=active,repeats=repeats,
                flags={f:int(f in enabled) for f in flags},status="BLOCKED_PENDING_INDIVIDUAL_QUALIFICATION"))
    return dict(source_pin=registry["source_pin"],qualification=False,execution_allowed=False,
        rows=rows,planned_runs=sum(r["repeats"] for r in rows),
        required_evidence=["source_build_identity","native_route_witness","geometry_parity","protected_channels","undo_redo","save_reopen","memory_and_timing","negative_domain_controls"])
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    with a.output.open("x",encoding="utf-8") as f: json.dump(plan(),f,indent=2)
if __name__=="__main__": main()
