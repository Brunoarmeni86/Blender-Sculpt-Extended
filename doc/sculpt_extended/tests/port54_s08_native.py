#!/usr/bin/env python3
"""Cumulative PORT54 S06/S08 patch; no native build or admission implied."""
import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

DONOR = "361abc4c6c830cef81088fc4953ddbbe53566430"
TARGET = "cb2693cfa64ec17e028002694d11d864c3442bce"
CCG = "source/blender/blenkernel/intern/subdiv_ccg.cc"
SCHEDULE = "source/blender/blenkernel/intern/subdiv_ccg_eval_schedule_t11.hh"
SCHEDULE_BLOB = "5ae73448c19a71baac6e260a8ab0206d90e3ccf3"

def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])

def once(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError("Unexpected anchor: " + old[:160])
    return text.replace(old, new, 1)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--donor", type=Path, required=True)
    p.add_argument("--target", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    donor, target, out = (x.resolve() for x in (a.donor, a.target, a.out))
    if donor == target or target in donor.parents or donor in target.parents:
        p.error("Use separate source trees")
    if any(out == x or x in out.parents for x in (donor, target)):
        p.error("Output must be outside source trees")
    if out.exists() or git(target, "status", "--porcelain"):
        p.error("Output must be new and target clean")
    if git(target, "rev-parse", "HEAD").decode().strip() != TARGET:
        p.error("Incorrect target")
    raw = git(donor, "show", DONOR + ":" + SCHEDULE)
    blob = hashlib.sha1(("blob %d\0" % len(raw)).encode() + raw).hexdigest()
    if blob != SCHEDULE_BLOB or (target / SCHEDULE).exists():
        raise RuntimeError("Schedule blob mismatch or path collision")
    # Use the independently reviewed S06 generator; its receipt remains separate.
    subprocess.run([sys.executable, str(Path(__file__).with_name("port54_s06_native.py")),
                    "--donor", str(donor), "--target", str(target),
                    "--out", str(out / "s06")], check=True)
    path = target / CCG
    original = path.read_bytes().decode("utf8")
    changed = once(original, '#include "BLI_task.hh"',
                   '#include "BLI_task.hh"\n#include "BLI_threads.hh"\n#include "subdiv_ccg_eval_schedule_t11.hh"')
    # Only the normal function is changed; other upstream scheduling stays intact.
    start = changed.index("static void subdiv_ccg_recalc_inner_grid_normals(")
    stop = changed.index("\n#endif", start)
    body = changed[start:stop]
    body = once(body, "  const OffsetIndices<int> faces = subdiv_ccg.faces;",
                """  const OffsetIndices<int> faces = subdiv_ccg.faces;
  const char *normal_env = std::getenv("BLENDER_SUBDIV_NORMAL_GRAIN_S08");
  const int threads = std::max(1, BLI_system_thread_count());
  const int64_t scratch_per_worker = scratch_elements * sizeof(float3);
  const int64_t selected_faces = face_mask.size();
  /* Whole faces remain indivisible tasks. Estimate using the global corner count.
   * Keep the legacy route for malformed ranges or large worker scratch. */
  const bool valid_counts = selected_faces >= 0 &&
                            selected_faces <= faces.size() &&
                            faces.size() > 0 &&
                            subdiv_ccg.grids_num >= faces.size();
  const bool adaptive = normal_env && normal_env[0] == '1' &&
                        normal_env[1] == '\\0' && valid_counts &&
                        scratch_per_worker <= (16 * 1024 * 1024) / threads;
  const int64_t estimated_grids = valid_counts ?
      (selected_faces * subdiv_ccg.grids_num + faces.size() - 1) / faces.size() : 0;
  const int grain = adaptive ?
      std::min(512, bke::subdiv_ccg_t11::scalar_face_grain(
          int(selected_faces), int(estimated_grids), subdiv_ccg.grid_area, threads)) : 512;""")
    body = once(body, "exec_mode::grain_size(512));", "exec_mode::grain_size(grain));")
    changed = changed[:start] + body + changed[stop:]
    path.write_bytes(changed.encode("utf8"))
    (target / SCHEDULE).write_bytes(raw)
    # Include the new untracked header in the diff without staging its contents.
    git(target, "add", "-N", "--", SCHEDULE)
    git(target, "diff", "--check")
    if set(git(target, "diff", "--name-only").decode().splitlines()) != {CCG, SCHEDULE}:
        raise RuntimeError("Unexpected paths")
    patch = git(target, "diff", "--binary", "--", CCG, SCHEDULE)
    (out / "port54_s06_s08.patch").write_bytes(patch)
    report = {"donor": DONOR, "target": TARGET, "scheduler_blob": blob,
              "patch_sha256": hashlib.sha256(patch).hexdigest(),
              "flags": {"BLENDER_SUBDIV_NORMAL_ROWS_S06": "OFF",
                        "BLENDER_SUBDIV_NORMAL_GRAIN_S08": "OFF"},
              "native_build": "NOT_RUN", "native_parity": "NOT_RUN"}
    (out / "port54_s08_receipt.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
