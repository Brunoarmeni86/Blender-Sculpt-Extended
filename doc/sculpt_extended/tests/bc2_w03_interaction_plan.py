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
def schedule(payload):
    """Round-robin repetitions with rotating order; no native execution authorization."""
    rows=payload["rows"]
    result=[]
    for domain in GROUPS:
        group=[r for r in rows if r["domain"]==domain]
        for repeat in range(1,max(r["repeats"] for r in group)+1):
            eligible=[r for r in group if r["repeats"]>=repeat]
            offset=(repeat-1)%len(eligible)
            ordered=eligible[offset:]+eligible[:offset]
            if repeat%2==0: ordered.reverse()
            for row in ordered:
                result.append(dict(domain=domain,case=row["case"],repeat=repeat,
                    flags=row["flags"],status="BLOCKED_PENDING_INDIVIDUAL_QUALIFICATION"))
    if len(result)!=payload["planned_runs"]:
        raise ValueError("schedule cardinality mismatch")
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    payload=plan()
    payload["schedule"]=schedule(payload)
    with a.output.open("x",encoding="utf-8") as f: json.dump(payload,f,indent=2)
if __name__=="__main__": main()
