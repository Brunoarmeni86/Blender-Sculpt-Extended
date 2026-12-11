"""Targeted offline FP32 experiment on the exact FIX01 archive and executable."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import zipfile

from stable01_fp32_forward_replay import run

ARCHIVE = "9634221a67ad7e68fde3324767ed1c38bae116e89150f42f4127d8205ff5e0b3"
SOURCE = "78843a803fdeaddb81bf40a9f6030ca6a6d6391c"
BINARY = "6bae34010669a1566dfa2abc23569a27da0f18f5459f8ee229d7760a59c2198b"
FIXTURES = {
    "ordinary_f22_c02on_11": "62b99f015542e5e01cc0f845c37c2a2efd76ba2a595f42afe306d0253838eaf0",
    "protected_f22_c02on_11": "6b47a2b7ce2301317d1dc746f219e455d652310e283960e2cfce9e71d40579b4",
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def source_check(source):
    def git(*args):
        return subprocess.check_output(["git","-C",str(source),*args],text=True).strip()
    if git("rev-parse","HEAD") != SOURCE or git("status","--porcelain","--untracked-files=no"):
        raise ValueError("Require exact clean FIX01 source checkout")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("archive","blender","source","probe","root"):
        p.add_argument("--"+key,required=True,type=Path)
    args = p.parse_args()
    archive, exe, source, probe = (getattr(args,k).resolve(strict=True)
                                   for k in ("archive","blender","source","probe"))
    root = args.root.resolve()
    source_check(source)
    if digest(archive) != ARCHIVE or digest(exe) != BINARY:
        raise ValueError("Archive or installed executable hash mismatch")
    version = subprocess.check_output([str(exe),"--version"],text=True,timeout=60)
    match = re.search(r"build hash:\s*([0-9a-f]{7,40})\b",version,re.I)
    if not match or not SOURCE.startswith(match[1].lower()):
        raise ValueError("Installed executable commit mismatch")
    subprocess.run([str(probe),"--self-test"],check=True,timeout=60)
    root.mkdir(exist_ok=False)
    report = {"source": SOURCE, "binary_sha256": BINARY, "archive_sha256": ARCHIVE,
              "probe_sha256":digest(probe), "diagnostic_only":True,
              "production_authority":False, "cases":{}}
    def save():
        (root/"fp32_review.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    save()
    native = source/"doc/sculpt_extended/tests/perf01_layer_native.py"
    with zipfile.ZipFile(archive) as z:
        names = {n.replace("\\","/"):n for n in z.namelist()}
        for cell, expected in FIXTURES.items():
            entry = report["cases"][cell] = {}
            folder = root/cell
            folder.mkdir()
            try:
                matches = [n for n in names if "/"+cell+"/" in n and n.endswith("/factory_layer.blend")]
                if len(matches) != 1:
                    raise ValueError("Missing or ambiguous original fixture")
                member = matches[0]
                prefix = member.rsplit("/",1)[0]
                fixture = folder/"factory_layer.blend"
                fixture.write_bytes(z.read(names[member]))
                if digest(fixture) != expected:
                    raise ValueError("Fixture hash mismatch")
                original = json.loads(z.read(names[prefix+"/STAGED_CHECK/flags.json"]))
                if original.get("BSE_PERF01_BINARY_COMMIT") != SOURCE or original.get("BSE_PERF01_PHASE") != "CHECK":
                    raise ValueError("Invalid original CHECK flags")
                flags = dict(original)
                flags.update(BSE_PERF01_OUT=str(folder),
                             BSE_PERF01_FIXTURE=str(fixture),
                             BLENDER_SCULPT_COLD_START_LOG=str(folder/"cold.log"),
                             BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(folder/"d4.csv"),
                             BLENDER_MULTIRES_LAYER_F22_FLOAT_TRACE="1")
                (folder/"flags.json").write_text(json.dumps(flags,indent=2),encoding="utf-8")
                inherited = ("BLENDER_","BSE_","T153","T13_","T15_","T12_","T09_","AUDIT17_")
                env = {k:v for k,v in os.environ.items() if not k.upper().startswith(inherited)}
                env.update(flags)
                cmd = [str(exe),"--factory-startup","--disable-autoexec",str(fixture),
                       "--python-exit-code","1","--python",str(native)]
                stdout = folder/"stdout.log"
                with stdout.open("wb") as out, (folder/"stderr.log").open("wb") as err:
                    entry["exit"] = subprocess.run(cmd,env=env,stdout=out,stderr=err,
                                                   timeout=1800).returncode
                if entry["exit"] != 0:
                    raise ValueError("Native CHECK failed")
                if digest(fixture) != expected:
                    raise ValueError("Fixture mutated during CHECK")
                source_check(source)
                if digest(exe) != BINARY or digest(probe) != report["probe_sha256"]:
                    raise ValueError("Binary changed during experiment")
                # Trace collection must reproduce the existing edited and
                # published surfaces and the original forward mismatch census.
                for label in ("INITIAL","EDITED_0","AFTER_0","EDITED_1","AFTER_1",
                              "EDITED_2","AFTER_2","AFTER_SAVE","LIFECYCLE_FINE"):
                    filename = label+".mrgeo"
                    old = hashlib.sha256(z.read(names[prefix+"/STAGED_CHECK/"+filename])).hexdigest()
                    if digest(folder/filename) != old:
                        raise ValueError("Original native surface differs: "+label)
                def forward_rows(raw):
                    return [line for line in raw.splitlines() if
                            line.startswith(("[PERF06_F22_FORWARD] ","[PERF06_F22_FORWARD_SAMPLE] "))]
                old_log = z.read(names[prefix+"/STAGED_CHECK/stdout.log"]).decode("utf-8",errors="replace")
                new_log = stdout.read_text(encoding="utf-8",errors="replace")
                old_rows = forward_rows(old_log)
                if not old_rows or old_rows != forward_rows(new_log):
                    raise ValueError("Original native forward census differs")
                entry["original_surfaces_exact"] = True
                entry["original_forward_census_exact"] = True
                entry["review"] = run(stdout,probe)
                entry["status"] = "COMPLETE_DIAGNOSTIC"
            except (OSError,ValueError,RuntimeError,subprocess.SubprocessError) as exc:
                entry["error"] = str(exc)
                entry["status"] = "INCOMPLETE"
            save()
    return int(any(x["status"]!="COMPLETE_DIAGNOSTIC" for x in report["cases"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
