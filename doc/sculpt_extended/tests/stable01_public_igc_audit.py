"""Classify IGC build messages without treating compiler success as runtime proof."""
import argparse
import json
import re
from pathlib import Path
import tempfile

STACK = re.compile(r"Stack call has been detected.*?private memory size is set to\s+(\d+)\s*B", re.I)
SPILL = re.compile(r"compiled SIMD(\d+)\s+allocated\s+(\d+)\s+regs and spilled around\s+(\d+)", re.I)
ARCH = re.compile(r"Build succeeded for\s*:\s*([\w.-]+)", re.I)
FATAL = re.compile(r"\b(?:fatal error|linker command failed|unable to find a Visual Studio installation|error MSB\d+|Stack overflow detected)\b", re.I)
def analyze(lines):
    stack, spill, arches, fatal = [], [], {}, []
    retries = 0
    for i, line in enumerate(lines,1):
        m = STACK.search(line)
        if m:
            stack.append(int(m[1]))
        m = SPILL.search(line)
        if m:
            spill.append(tuple(map(int,m.groups())))
        m = ARCH.search(line)
        if m:
            arch = m[1].rstrip(".").lower()
            arches[arch] = arches.get(arch,0)+1
        retries += "[RetryManager] Start recompilation" in line
        if FATAL.search(line):
            fatal.append({"line":i,"text":line.strip()[:500]})
    return {"architecture_success_messages":arches,"stack_warning_count":len(stack),
            "private_memory_bytes_values":sorted(set(stack)), "retry_messages":retries,
            "register_spill_warning_count":len(spill),
            "register_spill_max_reported":max((s[2] for s in spill),default=None),
            "fatal_indicators":fatal,"runtime_stack_verified":False,
            "link_verified":False,"release_authorized":False}
def selftest():
    r=analyze(["Stack call has been detected, the private memory size is set to 6960B.",
               "[RetryManager] Start recompilation of the kernel",
               "compiled SIMD8 allocated 128 regs and spilled around 205",
               "Build succeeded for : dg2.","Build succeeded for : dg2.",
               "clang++: linker command failed with exit code 1"])
    assert r["private_memory_bytes_values"]==[6960] and r["retry_messages"]==1
    assert r["architecture_success_messages"]=={"dg2":2} and r["register_spill_max_reported"]==205
    assert len(r["fatal_indicators"])==1 and not r["link_verified"]
    assert analyze(["Build succeeded for : arl-h.", "Build succeeded for : x.y."])["architecture_success_messages"] == {"arl-h":1,"x.y":1}
    assert not analyze([])["architecture_success_messages"]
    print("PUBLIC02_IGC_LOG_CONTRACT_OK")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--self-test",action="store_true")
    p.add_argument("--log",type=Path,action="append")
    p.add_argument("--out",type=Path)
    a=p.parse_args()
    if a.self_test:
        selftest()
        return
    if not a.log or not a.out:
        p.error("--log (repeatable) and --out required")
    reports=[]
    for path in a.log:
        with path.open("rb") as f:
            bom=f.read(4)
        encoding="utf-16" if bom.startswith((b"\xff\xfe",b"\xfe\xff")) else "utf-8-sig"
        with path.open(encoding=encoding,errors="replace") as f:
            reports.append({"log":str(path),**analyze(f)})
    with a.out.open("x",encoding="utf-8") as f:
        json.dump({"logs":reports,"release_authorized":False},f,indent=2)
if __name__=="__main__":
    main()
