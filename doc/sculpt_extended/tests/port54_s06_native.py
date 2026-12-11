#!/usr/bin/env python3
"""PORT54 pilot: recover the donor S06 rolling normal scratch in the pinned 5.4 CCG.
Only modifies the explicitly supplied clean, pinned 5.4 worktree when invoked.
No persistent DNA, no master/layer writes, no automatic enable.
"""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

DONOR = "361abc4c6c830cef81088fc4953ddbbe53566430"
TARGET = "cb2693cfa64ec17e028002694d11d864c3442bce"
PATH = "source/blender/blenkernel/intern/subdiv_ccg.cc"
DONOR_BLOB = "a53d2281e2c5bb8b304719b16252a6ef20dee291"
TARGET_BLOB = "25fcc8d73b08365bb04a71773837c456f6ac657a"

def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])

def read(repo, ref, expected):
    data = git(repo, "show", ref + ":" + PATH)
    actual = hashlib.sha1(("blob %d\0" % len(data)).encode() + data).hexdigest()
    if actual != expected:
        raise RuntimeError("Unexpected blob: " + actual)
    return data.decode("utf8")

def replace_once(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError("Expected one exact anchor: " + old[:120])
    return text.replace(old, new, 1)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", type=Path, required=True)
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    donor, target, out = (x.resolve() for x in (args.donor, args.target, args.out))
    if donor == target or target in donor.parents or donor in target.parents:
        parser.error("Use separate source trees")
    if target in out.parents or out == target or donor in out.parents or out == donor:
        parser.error("Output must be outside source trees")
    if git(target, "rev-parse", "HEAD").decode().strip() != TARGET:
        parser.error("Target must be the pinned upstream commit")
    if git(target, "status", "--porcelain"):
        parser.error("Target must be clean")
    original = read(target, TARGET, TARGET_BLOB)
    source = read(donor, DONOR, DONOR_BLOB)
    anchor = "static void subdiv_ccg_normals_two_rows_s06("
    end = "/* Recalculate normals which corresponds to non-boundaries elements of grids. */"
    start_index = source.index(anchor)
    stop_index = source.index(end, start_index)
    kernel = source[start_index:stop_index]
    if kernel.count("normal_quad_v3(") != 1 or kernel.count("add_v3_v3(") != 4:
        raise RuntimeError("Unexpected donor kernel")
    # Keep upstream path and seam averaging unchanged. Add one explicit opt-in.
    changed = replace_once(original, end, kernel + end)
    if "#include <cstdlib>" not in changed:
        # Put standard header after the initial license/comment and before an existing include.
        include = next(line for line in changed.splitlines() if line.startswith("#include "))
        changed = replace_once(changed, include, "#include <cstdlib>\n\n" + include)
    old = """  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  threading::EnumerableThreadSpecific<Array<float3>> face_normals_tls(
      [&]() { return Array<float3>(grid_size_1 * grid_size_1); });"""
    new = """  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  /* PORT54 S06: experimental, explicit opt-in. No ownership or seam changes. */
  const char *row_env = std::getenv("BLENDER_SUBDIV_NORMAL_ROWS_S06");
  const bool two_rows = row_env && row_env[0] == '1' && row_env[1] == '\\0' &&
                        grid_size_1 >= 2;
  const int64_t scratch_elements = two_rows ? 2LL * grid_size_1 :
                                             int64_t(grid_size_1) * grid_size_1;
  threading::EnumerableThreadSpecific<Array<float3>> face_normals_tls(
      [&]() { return Array<float3>(scratch_elements); });"""
    changed = replace_once(changed, old, new)
    old = """            subdiv_ccg_recalc_inner_face_normals(subdiv_ccg, face_normals, grid_index);
            subdiv_ccg_average_inner_face_normals(subdiv_ccg, face_normals, grid_index);"""
    new = """            if (two_rows) {
              subdiv_ccg_normals_two_rows_s06(subdiv_ccg, face_normals, grid_index);
            }
            else {
              subdiv_ccg_recalc_inner_face_normals(subdiv_ccg, face_normals, grid_index);
              subdiv_ccg_average_inner_face_normals(subdiv_ccg, face_normals, grid_index);
            }"""
    changed = replace_once(changed, old, new)
    if changed.count("subdiv_ccg_average_inner_face_grids(subdiv_ccg, key, face);") != original.count(
            "subdiv_ccg_average_inner_face_grids(subdiv_ccg, key, face);"):
        raise RuntimeError("Unexpected seam change")
    out.mkdir(parents=True, exist_ok=False)
    (target / PATH).write_bytes(changed.encode("utf8"))
    git(target, "diff", "--check")
    if git(target, "diff", "--name-only").decode().splitlines() != [PATH]:
        raise RuntimeError("Unexpected changed paths")
    patch = git(target, "diff", "--binary", "--", PATH)
    if not patch:
        raise RuntimeError("Empty patch")
    (out / "port54_s06.patch").write_bytes(patch)
    report = {"donor": DONOR, "target": TARGET, "donor_blob": DONOR_BLOB,
              "target_blob": TARGET_BLOB, "path": PATH,
              "patch_sha256": hashlib.sha256(patch).hexdigest(),
              "default": "OFF", "native_build": "NOT_RUN",
              "native_parity": "NOT_RUN", "runtime_authorized": False}
    (out / "port54_s06_receipt.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
