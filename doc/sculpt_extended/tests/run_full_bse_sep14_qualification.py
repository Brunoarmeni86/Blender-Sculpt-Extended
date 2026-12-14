# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP14 cumulative detached qualification. No production publication.

Host: run with ordinary Python 3 and a freshly built candidate Blender.
The same file is invoked inside Blender for independent native receipts.
A BLOCKED corrected rebase is not a PASS and never widens tolerances.
"""
import argparse
from array import array
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

PREFIX = "BLENDER_MULTIRES_SEPARATE_"
TOPOLOGY = "[BSE_SEP14_TOPOLOGY]"
MEMORY = "[BSE_SEP14_MEMORY]"
REFUSAL = "SEP14 connected diagnostic refused"
SUCCESS = "SEP14 connected topology validated; publication refused"


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()


def layer_surfaces(obj, bpy):
    """Bitwise hashes, not a dense stack retained across comparisons."""
    mod = obj.modifiers[0]
    layers = list(mod.sculpt_layers)
    controls = [(l.strength, l.visible) for l in layers]

    def geometry():
        bpy.context.view_layer.update()
        ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        mesh = ev.to_mesh()
        try:
            require(mesh and len(mesh.vertices) > 0, "empty evaluated mesh")
            h = hashlib.sha256()
            for domain, attr, size, kind in (
                (mesh.vertices, "co", 3, "f"),
                (mesh.loops, "vertex_index", 1, "i"),
                (mesh.polygons, "loop_total", 1, "i"),
            ):
                values = array(kind, [0]) * (len(domain)*size)
                domain.foreach_get(attr, values)
                h.update(len(domain).to_bytes(8, "little"))
                h.update(values.tobytes())
            return h.hexdigest()
        finally:
            ev.to_mesh_clear()

    result = {"composed": geometry()}
    try:
        for l in layers:
            l.visible = False
        result["muted"] = geometry()
        for l in layers:
            l.visible = True
            for strength in (1.0, -1.0):
                l.strength = strength
                require(l.strength == strength, "layer strength not set")
                result[f"{l.sculpt_uid}:{strength}"] = geometry()
            require(result[f"{l.sculpt_uid}:1.0"] != result["muted"],
                    "vacuous isolated layer")
            l.visible = False
    finally:
        for l, (strength, visible) in zip(layers, controls):
            l.strength = strength
            l.visible = visible
    require(geometry() == result["composed"], "controls failed to restore geometry")
    return result


def selection(face_points, pattern):
    """Independent coarse point/edge closure from oriented face cycles."""
    n = len(face_points)
    require(n > 1, "nontrivial cage")
    edges = [set(tuple(sorted((v, p[(i+1) % len(p)])))
                 for i, v in enumerate(p)) for p in face_points]
    points = [set(p) for p in face_points]
    adjacency = [{j for j in range(n) if i != j and points[i] & points[j]}
                 for i in range(n)]
    root = next((i for i in range(n) if adjacency[i]), None)
    require(root is not None, "no connected faces")
    component = {root}
    queue = [root]
    while queue:
        for j in adjacency[queue.pop()]:
            if j not in component:
                component.add(j)
                queue.append(j)
    if pattern == "single":
        chosen = {root}
    elif pattern == "notch":
        chosen = component - {root}
    elif pattern == "island":
        require(len(component) < n, "negative fixture needs disconnected islands")
        chosen = component
    elif pattern in ("all", "wrong_type", "both_flags"):
        chosen = set(range(n)) if pattern == "all" else {root}
    else:
        raise RuntimeError("unknown selection")
    sides = [set(), set()]
    edge_sides = [set(), set()]
    for i in range(n):
        side = int(i in chosen)
        sides[side].update(points[i])
        edge_sides[side].update(edges[i])
    return chosen, len(sides[0] & sides[1]), len(edge_sides[0] & edge_sides[1])


def native(argv):
    import bpy
    import bmesh
    sys.path.insert(0, str(Path(__file__).parent))
    from full_bse_separate_corrected_probe import snapshot
    p = argparse.ArgumentParser()
    p.add_argument("--native", action="store_true")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--pattern", required=True)
    p.add_argument("--lane", required=True)
    p.add_argument("--expected-fixture", required=True)
    a = p.parse_args(argv)
    fixture = Path(bpy.data.filepath)
    require(digest(fixture) == a.expected_fixture, "input hash")
    objects = [ob for ob in bpy.context.scene.objects
               if ob.type == "MESH" and len(ob.modifiers) == 1
               and ob.modifiers[0].type == "MULTIRES"]
    require(len(objects) == 1, "one source mesh")
    obj = objects[0]
    mod = obj.modifiers[0]
    require(obj.mode == "OBJECT" and len(mod.sculpt_layers) > 0, "layered Object mode")
    corrected = any(l.residual_stage_count for l in mod.sculpt_layers)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    # Ordinary multilayer source witnesses cover each independently isolated
    # layer and the composed/zero states. Corrected source replay remains
    # the separate pinned E5F1/E5F2B1 native campaign.
    before_surfaces = None if corrected else layer_surfaces(obj, bpy)
    chosen, shared_verts, shared_edges = selection(
        [tuple(p.vertices) for p in obj.data.polygons], a.pattern)
    require(bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}, "enter Edit")
    bpy.ops.mesh.select_mode(type="FACE")
    bpy.ops.mesh.select_all(action="DESELECT")
    bm = bmesh.from_edit_mesh(obj.data)
    bm.faces.ensure_lookup_table()
    for i in chosen:
        bm.faces[i].select_set(True)
    bm.select_flush_mode()
    bmesh.update_edit_mesh(obj.data)
    bpy.context.view_layer.update()
    before = snapshot(obj)
    started = time.perf_counter()
    try:
        result = bpy.ops.mesh.separate(type="LOOSE" if a.pattern == "wrong_type" else "SELECTED")
    except RuntimeError as exc:
        outcome = str(exc)
    else:
        raise RuntimeError(f"explicit SEP14 must refuse, got {result}")
    elapsed = time.perf_counter() - started
    require(snapshot(obj) == before, "source Edit snapshot changed")
    if before_surfaces is not None:
        require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "exit Edit")
        require(layer_surfaces(obj, bpy) == before_surfaces, "source layer surfaces changed")
    require(digest(fixture) == a.expected_fixture, "input changed")
    a.output.write_text(json.dumps(dict(
        result="REFUSED_UNCHANGED", operator_outcome=outcome,
        fixture_sha256=a.expected_fixture, pattern=a.pattern, lane=a.lane,
        corrected=corrected, level=mod.total_levels, layers=len(mod.sculpt_layers),
        corners=len(obj.data.loops), chosen=sorted(chosen),
        shared_verts=shared_verts, shared_edges=shared_edges,
        source_snapshot_exact=True, source_layer_hashes=before_surfaces,
        operator_seconds=elapsed,
    ), indent=2), encoding="utf-8")


def validate(log, receipt, pattern, lane):
    lines = [l.strip() for l in log.splitlines()]
    require(receipt.get("result") == "REFUSED_UNCHANGED" and
            receipt.get("source_snapshot_exact") is True, "source state receipt")
    require(receipt.get("pattern") == pattern and receipt.get("lane") == lane,
            "receipt identity")
    require(not any("publish=1" in l for l in lines if l.startswith("[BSE_")),
            "unexpected publication")
    require(lines.count("Switching to fully guarded memory allocator.") == 1,
            "guarded allocator not activated")
    topology = [l for l in lines if l.startswith(TOPOLOGY)]
    mem = [l for l in lines if l.startswith(MEMORY if lane == "topology"
                                           else "[BSE_SEPARATE_MEMORY]")]
    outcome = receipt["operator_outcome"]
    sv, se = receipt["shared_verts"], receipt["shared_edges"]
    require(isinstance(receipt.get("operator_seconds"), (int, float)) and
            0 <= receipt["operator_seconds"] < float("inf"), "operator timing")
    if not receipt["corrected"]:
        require(len(receipt.get("source_layer_hashes") or {}) == 2+2*receipt["layers"],
                "independent original layer states")
    if pattern in ("all", "wrong_type", "both_flags"):
        require(REFUSAL in outcome and not topology and not mem,
                "early refusal did not precede allocation")
        return {"result": "PASS_REFUSAL"}
    if pattern == "island":
        require(sv == se == 0 and not topology and len(mem) == 1 and
                "result=REFUSED publish=0" in mem[0] and
                "SEP14 connected topology refused" in outcome,
                "disconnected negative did not reach native closure")
        return {"result": "PASS_REFUSAL"}
    require(sv > 0 and se > 0, "nonvacuous connected cut")
    wanted = (f"{TOPOLOGY} shared_verts={sv} shared_edges={se} "
              f"corners={receipt['corners']} oriented_exact=1 cage_exact=1 publish=0")
    require(topology == [wanted] and len(mem) == 1, "native topology/memory witness")
    m = re.fullmatch(r".*baseline=(\d+) peak=(\d+) end=(\d+)(?: .*)?", mem[0])
    require(m is not None, "invalid guarded memory marker")
    baseline, peak, end = map(int, m.groups())
    require(baseline > 0 and peak >= max(baseline, end), "invalid memory accounting")
    stage = dict(baseline_bytes=baseline, peak_bytes=peak, end_bytes=end,
                 additional_peak_bytes=peak-baseline, shared_verts=sv, shared_edges=se,
                 operator_seconds=receipt["operator_seconds"], level=receipt["level"],
                 layers=receipt["layers"])
    if lane == "topology":
        require(SUCCESS in outcome and
                mem[0].endswith(f" level={receipt['level']} layers={receipt['layers']} detached=1 result=MATCH publish=0"),
                "topology witness failed")
        stage["result"] = "PASS_TOPOLOGY"
    elif receipt["corrected"]:
        wanted_result = ("Separate carry probe validated both children" if lane == "carry"
                         else "Separate Low solve probe validated both children")
        if wanted_result not in outcome:
            stage.update(result="BLOCKED", reason=outcome)
        else:
            marker = "carry" if lane == "carry" else "low_solve"
            require([l for l in lines if l.startswith(f"[BSE_SEPARATE] {marker}_child=")] ==
                    [f"[BSE_SEPARATE] {marker}_child={i} full_exact=1 muted_exact=1 channels_exact=1 publish=0"
                     for i in (0, 1)], "corrected native witness")
            stage["result"] = "PASS_CORRECTED_PRIVATE"
    else:
        if "Separate direct subset validated" not in outcome:
            stage.update(result="BLOCKED", reason=outcome)
        else:
            require([l for l in lines if l.startswith("[BSE_SEP14_REBASE]")] ==
                    [f"[BSE_SEP14_REBASE] child={i} layers={receipt['layers']} local_frames=1 channels_exact=1 publish=0"
                     for i in (0, 1)], "ordinary per-layer local rebase witness")
            require(len(receipt.get("source_layer_hashes") or {}) == 2+2*receipt["layers"],
                    "independent original layer states")
            stage["result"] = "PASS_ORDINARY_LOCAL"
    if stage["result"].startswith("PASS") and lane != "topology":
        require(lines.count("[BSE_SEPARATE] companion_pair_provenance=1 publish=0") == 1,
                "pair ownership witness missing")
    return stage


def host(argv):
    sys.path.insert(0, str(Path(__file__).parent))
    from run_full_bse_separate_pinned_replay import FIXTURES
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "root", "saved-fixtures", "output"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--expected-binary", required=True)
    a = p.parse_args(argv)
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = a.blender.resolve(strict=True)
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith((PREFIX, "BSE_RC2_"))}
    manifest = dict(result="INCOMPLETE", binary_sha256=digest(exe), stages=[],
                    scope="detached diagnostics; no live-reader or production qualification")

    def write():
        (out/"results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    def run(label, script, arguments, extra, fixture=None, timeout=1200):
        cfg = out/("config_"+label)
        cfg.mkdir()
        cmd = [str(exe), "--background", "--factory-startup", "--disable-autoexec",
               "--debug-memory"]
        if fixture is not None:
            cmd += [str(fixture)]
        cmd += ["--python-exit-code", "1", "--python", str(script), "--"] + arguments
        log = out/(label+".log")
        with log.open("wb") as stream:
            rc = subprocess.run(cmd, env=dict(env, BLENDER_USER_CONFIG=str(cfg), **extra),
                                stdout=stream, stderr=subprocess.STDOUT,
                                timeout=timeout, check=False).returncode
        require(rc == 0, f"{label}: native exit {rc}")
        return log.read_text(encoding="utf-8", errors="replace")

    def record(label, fn):
        stage = {"stage":label, "result":"FAIL"}
        try:
            stage.update(fn())
        except Exception as exc:
            stage["error"] = str(exc)
        manifest["stages"].append(stage)
        write()
        print(label, stage["result"], flush=True)

    def case(label, fixture, sha, pattern, lane):
        require(digest(fixture) == sha, "pinned source")
        receipt = out/(label+".json")
        extra = {PREFIX+("CONNECTED_TOPOLOGY_V01" if lane == "topology"
                         else "CONNECTED_REBASE_V01"):"1"}
        if lane == "carry":
            extra[PREFIX+"CARRY_V01"] = "1"
        elif lane == "numeric":
            extra[PREFIX+"LOW_SOLVE_V01"] = "1"
        if pattern == "both_flags":
            extra[PREFIX+"CONNECTED_REBASE_V01"] = "1"
        log = run(label, Path(__file__).resolve(),
                  ["--native", "--output", str(receipt), "--pattern", pattern,
                   "--lane", lane, "--expected-fixture", sha], extra, fixture)
        j = json.loads(receipt.read_text(encoding="utf-8"))
        require(j["fixture_sha256"] == sha and digest(fixture) == sha, "source changed")
        return validate(log, j, pattern, lane)

    try:
        require(manifest["binary_sha256"] == a.expected_binary.lower(), "binary hash")
        # No scan of source/build/install directories; only prior diagnostic reports.
        reports = list(a.root.glob("SEP13*_REPORT_*"))
        indexed = {}
        for folder in reports:
            if folder.is_dir():
                for path in folder.rglob("*.blend"):
                    indexed.setdefault(path.name, []).append(path)
        for (origin, name), (sha, _, _) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            label = origin+"_"+name
            matches = [f for f in indexed.get(name+".blend", []) if digest(f) == sha]
            if not matches:
                record(label+"_input", lambda: require(False, "missing pinned original fixture"))
                continue
            fixture = sorted(matches)[0]
            for pattern, lane in (("single","topology"), ("notch","topology"),
                                  ("island","topology"), ("all","topology"),
                                  ("wrong_type","topology"), ("both_flags","topology"),
                                  ("single","carry" if name.endswith("carry") else "numeric")):
                tag = label+"_"+pattern+"_"+lane
                record(tag, lambda tag=tag, pattern=pattern, lane=lane:
                       case(tag, fixture, sha, pattern, lane))
        seed = Path(__file__).with_name("full_bse_sep14_multilayer_seed_native.py")
        for level, count, width in ((3,3,2),(3,5,2),(5,3,4),(6,3,3),(7,3,3)):
            label = f"L{level}_{count}layers_W{width}"
            fixture = out/(label+".blend")
            def make():
                run(label+"_seed", seed, ["--output", str(fixture), "--reference-free",
                    "--level", str(level), "--layers", str(count), "--grid-width", str(width)], {})
                j = json.loads(fixture.with_suffix(".seed.json").read_text(encoding="utf-8"))
                require(j["result"] == "PASS" and j["level"] == level and
                        len(j["layers"]) == count and len(j["individual_effects"]) == count and
                        all(min(e) > 1e-4 for e in j["individual_effects"]) and
                        digest(fixture) == j["sha256"], "nonvacuous multilayer seed")
                return dict(result="PASS_SEED", fixture_sha256=j["sha256"],
                            ccg_samples=j["ccg_samples"], layer_count=count, level=level)
            record(label+"_seed", make)
            stage = manifest["stages"][-1]
            if stage["result"] != "PASS_SEED":
                continue
            sha = stage["fixture_sha256"]
            for pattern, lane in (("single","topology"),("notch","topology"),
                                  ("notch","ordinary")):
                tag = label+"_"+pattern+"_"+lane
                record(tag, lambda tag=tag, pattern=pattern, lane=lane:
                       case(tag, fixture, sha, pattern, lane))
        def replay():
            runner = Path(__file__).with_name("run_full_bse_separate_child_session.py")
            target = out/"e5f2b1_regression"
            with (out/"e5f2b1_regression.log").open("wb") as stream:
                rc = subprocess.run([sys.executable, "-B", str(runner), "--blender", str(exe),
                    "--saved-fixtures", str(a.saved_fixtures), "--output", str(target),
                    "--expected-binary", manifest["binary_sha256"]], env=env, stdout=stream,
                    stderr=subprocess.STDOUT, timeout=7200, check=False).returncode
            j = json.loads((target/"results.json").read_text(encoding="utf-8"))
            require(rc == 0 and j["result"] == "PASS" and len(j["stages"]) == 16 and
                    sum(s["ready"] for s in j["stages"]) == 128 and
                    all(s["persisted_exact"] and s["post_normal_exact"] for s in j["stages"]),
                    "E5F2B1 regression")
            return dict(result="PASS_REGRESSION", ready=128)
        record("E5F2B1_regression", replay)
        require(digest(exe) == manifest["binary_sha256"], "binary changed")
        results = [s["result"] for s in manifest["stages"]]
        manifest["expected_stages"] = 77
        manifest["result"] = ("FAIL" if "FAIL" in results or len(results) != 77 else
                              "BLOCKED" if "BLOCKED" in results else
                              "PASS_DETACHED_SCOPE")
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("SEP14:", manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS_DETACHED_SCOPE" else 1


if __name__ == "__main__":
    if "--native" in sys.argv:
        native(sys.argv[sys.argv.index("--")+1:])
    else:
        sys.exit(host(sys.argv[1:]))
