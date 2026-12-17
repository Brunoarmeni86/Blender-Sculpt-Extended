"""Static dependency audit, not native route qualification."""
from collections import defaultdict
from bc2_w03_interaction_plan import plan
from bc2_w03_interaction_bindings import BINDINGS

def audit():
    payload=plan()
    groups=defaultdict(list)
    issues=[]
    for row in payload["rows"]:
        domain,case,flags=row["domain"],row["case"],row["flags"]
        groups[(domain,tuple(sorted(flags.items())))].append(case)
        for suffix in ("HALO","AVOID_DUPLICATE"):
            if flags.get("BLENDER_SCULPT_V4_COMPACT_"+suffix) and not flags.get("BLENDER_SCULPT_V4_COMPACT"):
                issues.append({"domain":domain,"case":case,"error":"missing compact prerequisite"})
        if domain!="MESH" and any(v for k,v in flags.items() if k.startswith("BLENDER_SCULPT_V4_COMPACT")):
            issues.append({"domain":domain,"case":case,"error":"compact outside Mesh"})
        missing=[c for c in row["candidates"] if c not in BINDINGS]
        if missing: issues.append({"domain":domain,"case":case,"missing_bindings":missing})
    aliases=[{"domain":d,"flags":dict(f),"cases":cases} for (d,f),cases in groups.items() if len(cases)>1]
    return {"planned_rows":len(payload["rows"]),"unique_domain_flag_sets":len(groups),
            "aliases":aliases,"issues":issues,"execution_allowed":False,
            "notes":["Equal flags do not imply equal workload or stress coverage.",
                     "Same-session interactions and native route witnesses remain unverified."]}
if __name__=="__main__":
    import json
    print(json.dumps(audit(),indent=2))
