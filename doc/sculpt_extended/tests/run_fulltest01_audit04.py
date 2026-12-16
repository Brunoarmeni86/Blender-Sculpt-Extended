# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent FIX02 audit C–G. No build, no modification of input files.

Offline: --fix02 ZIP --audit03 ZIP --out NEW_DIR
Optional native: additionally --blender EXE [--populated-fixture BLEND
 --populated-object NAME] [--lion-fixture BLEND --lion-object NAME].
Native tests use isolated processes and one extra subdivision level by default.
Exit 0 only if every required check is PASS; 1 for FAIL, 2 for incomplete.
"""
import argparse
from array import array
from collections import Counter
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time
import zipfile

BUILD = "fb7c0b0f680e25295d72a7f65167113bb4954f80"
BINARY = "1364db12bcdc7d84beb61fe22521fdd5ef9ac5bb2a2b7ce2ce25c8e0f5694ff4"
NATIVE_BUILDS = { "fix02": (BUILD, BINARY), "h2": ("9bf8d3c88fc0597cfcb2b23c5e5dcbd5a78a1727", "4c39129a5dc2875b5a0ee082a2b3fa86b37779e77b618e0600b2e6c2113723ba") }
PROFILES = ("P00_REFERENCE", "P01_COMPACT", "P02_V08_V10", "P03_V07_V10",
            "P04_CCG_AUTO", "P05_SUPPORT_SCRATCH", "P06_DENSE_TANGENT")
CASES = tuple(f"{p}_{i:02}" for p in PROFILES for i in range(3))
P = "BLENDER_SCULPT_SUBDIVIDE_"
MARKERS = {
    "LAST_WRITER_V07": ("SUBDIVIDE_LAST_WRITER_V07", lambda d: d.get("eligible") == "1" and int(d.get("unique_grids", 0)) > 0),
    "DETAIL_CACHE_V08": ("SUBDIVIDE_DETAIL_CACHE_V08", lambda d: d.get("state") in ("BUILD", "HIT")),
    "ORIGINAL_XYZ_V08": ("SUBDIVIDE_ORIGINAL_XYZ_V08", lambda d: d.get("state") in ("BUILD", "HIT")),
    "DIRECT_TANGENT_V09": ("SUBDIVIDE_DIRECT_TANGENT_V09", lambda d: d.get("state") == "ACTIVE" and int(d.get("grids", 0)) > 0),
    "ZERO_SCAN_V10": ("SUBDIVIDE_ZERO_SCAN_V10", lambda d: int(d.get("grids", 0)) > 0),
    "SUPPORT_SCRATCH_V10": ("SUBDIVIDE_SUPPORT_SCRATCH_V10", lambda d: d.get("ok") == "1"),
}

def digest(p):
    h = hashlib.sha256()
    with Path(p).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def write(p, data):
    tmp = p.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    tmp.replace(p)

def check(ok, **details):
    return {"status": "PASS" if ok else "FAIL", **details}

def unknown(reason, status="NOT_OBSERVABLE", **details):
    return {"status": status, "reason": reason, **details}

def section(rows):
    # Disabled selectors are not required checks; missing evidence still is.
    states = [r["status"] for r in rows.values() if r["status"] != "SKIPPED"]
    return {"status": "FAIL" if "FAIL" in states else
            "PASS" if states and all(s == "PASS" for s in states) else "NOT_OBSERVABLE",
            "checks": rows}

def guarded(fn):
    try:
        return fn()
    except Exception as exc:
        return check(False, error=repr(exc))

def require(ok, message):
    if not ok:
        raise RuntimeError(message)

def v07_counters(fields):
    rows = []
    for d in fields:
        try:
            eligible, side, unique, fallback, source, emitted = (
                int(d[k]) for k in ("eligible", "side", "unique_grids",
                                    "fallback_grids", "source_visits", "emitted_visits"))
            ok = (eligible in (0, 1) and side > 0 and
                  min(unique, fallback, source, emitted) >= 0 and
                  emitted <= source and (eligible == 1 or unique == 0) and
                  (unique == 0 or emitted >= unique * side * side) and
                  (unique != 0 or source == emitted))
            rows.append(check(ok, counters=d, saved_visits=source-emitted))
        except (KeyError, ValueError, TypeError) as exc:
            rows.append(check(False, error=repr(exc), counters=d))
    if not rows:
        return unknown("no V07 counter records")
    return check(all(r["status"] == "PASS" for r in rows), invocations=rows,
                 scope="completed traversal counters; not transaction publication")

def v08_shadow_checks(log):
    rows = {}
    for tag, count, mismatch, state in (
        ("DETAIL_VERIFY_V08", "grids", "mismatches", None),
        ("ORIGINAL_PROBE_V08", "vertices", "mismatch_vertices", "COMPARE"),
    ):
        records = [dict(re.findall(r"(\w+)=([^\s]+)", line))
                   for line in log.splitlines()
                   if line.startswith("[SUBDIVIDE_" + tag + "]")]
        checks = []
        for d in records:
            if state is not None and d.get("state") != state:
                continue
            try:
                n, bad = int(d[count]), int(d[mismatch])
                checks.append(check(False, counters=d) if n < 0 or bad != 0
                              else check(True, counters=d) if n > 0
                              else unknown("empty comparison", counters=d))
            except (KeyError, ValueError, TypeError) as exc:
                checks.append(check(False, error=repr(exc), counters=d))
        rows[tag] = (section(dict(enumerate(checks))) if checks
                     else unknown("no native shadow comparison"))
    return rows

def v10_scratch_counters(fields):
    if not fields:
        return unknown("no scratch retention records")
    rows = []
    for d in fields:
        try:
            before, after, ok = (int(d[k]) for k in ("before_bytes", "after_bytes", "ok"))
            rows.append(check(min(before, after) >= 0 and ok in (0, 1),
                              counters=d, retained_delta=after-before))
        except (KeyError, ValueError, TypeError) as exc:
            rows.append(check(False, counters=d, error=repr(exc)))
    return check(all(r["status"] == "PASS" for r in rows), invocations=rows,
                 scope="retained scratch counters only; not peak memory or thread ownership")

def marker_checks(log, flags):
    rows = {}
    for flag, (tag, active) in MARKERS.items():
        lines = [s for s in log.splitlines() if s.startswith("[" + tag + "]")]
        fields = [dict(re.findall(r"(\w+)=([^\s]+)", s)) for s in lines]
        enabled = flags.get(P + flag) == "1"
        try:
            hits = sum(active(d) for d in fields)
            if any(int(d.get("fallback_grids", 0)) < 0 for d in fields):
                raise ValueError("negative fallback count")
        except (ValueError, TypeError) as exc:
            rows[flag] = check(False, reason="malformed native marker", error=repr(exc))
            continue
        fallback = [d for d in fields if d.get("state") in ("BYPASS", "SHADOW")
                    or d.get("eligible") == "0" or d.get("ok") == "0"
                    or int(d.get("fallback_grids", 0)) > 0]
        if not enabled:
            result = check(False, reason="disabled selector emitted active evidence") if hits else unknown("selector disabled", "SKIPPED")
        elif hits:
            result = check(True, scope="at least one observed invocation, not full coverage")
        else:
            result = unknown("no positive native evidence" if not lines else "only non-active or ineligible evidence")
        # Existing markers are observations, not proof of completed publication.
        eligibility = ("OBSERVED_ELIGIBLE" if any(d.get("eligible") == "1" for d in fields)
                       else "OBSERVED_INELIGIBLE" if any(d.get("eligible") == "0" for d in fields)
                       else "NOT_OBSERVABLE")
        rows[flag] = {**result, "requested": enabled, "hits": hits,
                      "eligibility": eligibility,
                      "activity": "OBSERVED" if hits else "NOT_OBSERVABLE",
                      "fallback": "OBSERVED" if fallback else "NOT_OBSERVABLE",
                      "completed_execution": "NOT_OBSERVABLE",
                      "validated": "NOT_OBSERVABLE",
                      "records": fields, "fallback_records": fallback}
        if flag == "LAST_WRITER_V07" and (enabled or fields):
            rows[flag+"_counter_integrity"] = v07_counters(fields)
        if flag == "SUPPORT_SCRATCH_V10" and (enabled or fields):
            rows[flag+"_counter_integrity"] = v10_scratch_counters(fields)
        if flag == "ZERO_SCAN_V10" and enabled:
            rows[flag+"_storage_equivalence"] = unknown(
                "scan activity does not prove empty-grid storage equivalence")
    shadow = v08_shadow_checks(log)
    for tag, flag in (("DETAIL_VERIFY_V08", "DETAIL_CACHE_V08"),
                      ("ORIGINAL_PROBE_V08", "ORIGINAL_XYZ_V08")):
        if flags.get(P + flag) == "1" or shadow[tag]["status"] != "NOT_OBSERVABLE":
            rows[tag] = shadow[tag]
    return rows

def compare_audit03(row, co_tol, no_tol):
    if row.get("count_mismatch"):
        return {key: check(False, reason="count mismatch") for key in ("exact", "coordinates", "normals", "topology")}
    mapped = row.get("nearest_bijective") is True
    topo = row.get("indexed_topology") is True or (mapped and row.get("mapped_topology") is True)
    geo = row["indexed"] if row.get("indexed_topology") else row.get("nearest", {})
    norms = row["indexed_normals"] if row.get("indexed_topology") else row.get("mapped_normals", {})
    def limit(item, tol):
        v = item.get("max")
        return isinstance(v, (int, float)) and math.isfinite(v) and 0 <= v <= tol
    return {
        "exact": check(row["indexed"].get("different") == 0 and row["indexed_normals"].get("different") == 0 and row.get("indexed_topology") is True, metrics=row["indexed"]),
        "coordinates": check((mapped or row.get("indexed_topology") is True) and limit(geo, co_tol), metrics=geo, tolerance=co_tol),
        "normals": check((mapped or row.get("indexed_topology") is True) and limit(norms, no_tol), metrics=norms, tolerance=no_tol),
        "topology": check(topo, indexed=row.get("indexed_topology"), mapped=row.get("mapped_topology")),
    }

def offline(args, out, report):
    with zipfile.ZipFile(args.fix02) as z, zipfile.ZipFile(args.audit03) as a:
        names = {n.replace("\\", "/"): n for n in z.namelist()}
        def read(n):
            return z.read(names[n])
        full = json.loads(read("results/FULLTEST01.json"))
        geom = json.loads(a.read("AUDIT03.json"))
        require(full["commit"] == BUILD and full["binary_sha256"].lower() == BINARY, "FIX02 identity mismatch")
        require(geom["build_hash"] == BUILD[:12] and set(geom["cases"]) == set(CASES), "AUDIT03 identity or coverage mismatch")
        records = {}
        c, d, e, f = {}, {}, {}, {}
        for case in CASES:
            prefix = "results/" + case + "/"
            r = json.loads(read(prefix + "receipt.json"))
            g = geom["cases"][case]
            raw = read(prefix + "roundtrip.blend")
            require(hashlib.sha256(raw).hexdigest() == g["file_sha256"], case + " blend hash mismatch")
            require(r["build_hash"] == BUILD[:12], case + " receipt build mismatch")
            records[case] = r
            for kind in ("reference", "reopen_repeat"):
                for key, result in compare_audit03(g[kind], args.co_tol, args.normal_tol).items():
                    c[f"{case}/{kind}/{key}"] = result
            for flag, result in marker_checks(read(prefix+"process.log").decode(errors="replace"), r["requested_flags"]).items():
                d[f"{case}/{flag}"] = result
            final = r["levels"][-1]["state"]
            e[case+"/receipt_roundtrip"] = check(final == r["reopened"], scope="evaluated surface and metadata only")
            f[case+"/metadata"] = check(r["before"]["layers"] == final["layers"] == r["reopened"]["layers"], scope="empty fixture metadata only")
        c["isolated_serial_parallel"] = unknown("historical profiles change several selectors; independent fresh runs required")
        d["phase_complete_native_coverage"] = unknown("historical log does not establish invocation coverage")
        for key in ("raw_MDisps", "grid_mask_exact", "High_Axis_Low_payload", "ownership_no_alias"):
            e[key] = unknown("not exposed by verified RNA interface")
        f["populated_data"] = unknown("FIX02 fixture contains empty layers")
        report.update(C=section(c), D=section(d), E=section(e), F=section(f))
        report["G"] = section({"lion_benchmark": unknown("artist fixture not supplied", "SKIPPED")})
        report["historical"] = {"fix02_status": full["status"], "matrix_exact_parity": full["matrix_exact_parity"],
                               "archive_sha256": digest(args.fix02), "audit03_sha256": digest(args.audit03),
                               "timing_seconds": {p: [sum(x["seconds"] for x in records[f"{p}_{i:02}"]["levels"]) for i in range(3)] for p in PROFILES}}
        # Materialize only the selected reference, never extract arbitrary archive paths.
        if args.blender:
            seed = out / "reference.blend"
            seed.write_bytes(read("results/P00_REFERENCE_00/roundtrip.blend"))
            return seed, records
    return None, records

def finished(result, label):
    require(result == {"FINISHED"}, label + ": " + repr(result))

def native_snapshot(obj):
    import bpy
    bpy.context.view_layer.update()
    mesh = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
    v = array("f", [0]) * (3 * len(mesh.vertices))
    mesh.vertices.foreach_get("co", v)
    require(len(v) and all(math.isfinite(x) for x in v), "empty/nonfinite evaluated surface")
    # Exact vertex indexing and polygon/edge connectivity.
    h = hashlib.sha256()
    for seq in (mesh.edges, mesh.polygons):
        h.update(array("Q", [len(seq)]).tobytes())
        for item in seq:
            h.update(array("I", [len(item.vertices), *item.vertices]).tobytes())
    normals = array("f", [0]) * len(v)
    mesh.vertices.foreach_get("normal", normals)
    require(all(math.isfinite(x) for x in normals), "nonfinite vertex normals")
    return v, h.hexdigest(), normals

def delta(a, b):
    require(len(a[0]) == len(b[0]) and a[1] == b[1], "indexed topology changed")
    maximum = squares = 0.0
    n = len(a[0])//3
    for i in range(0, len(a[0]), 3):
        q = sum((a[0][i+j] - b[0][i+j])**2 for j in range(3))
        maximum = max(maximum, q)
        squares += q
    return {"max": math.sqrt(maximum), "rms": math.sqrt(squares/n)}

def bitwise_equal(a, b):
    return a[1] == b[1] and a[0].tobytes() == b[0].tobytes() and a[2].tobytes() == b[2].tobytes()

def normal_delta(a, b):
    return delta((a[2], a[1]), (b[2], b[1]))

def meta(mod):
    return [[l.name, l.sculpt_uid, l.strength, l.residual_stage_count] for l in mod.sculpt_layers]

def masks(obj):
    # Base mesh attribute only; never equate to per-grid mask storage.
    a = obj.data.attributes.get(".sculpt_mask")
    if a is None:
        return None
    if a.domain != "POINT" or a.data_type != "FLOAT" or not len(a.data):
        raise RuntimeError("unexpected base mask layout")
    v = array("f", [0]) * len(a.data)
    a.data.foreach_get("value", v)
    require(all(math.isfinite(x) and 0 <= x <= 1 for x in v), "invalid base mask")
    return hashlib.sha256(v.tobytes()).hexdigest()

def layers(obj, mod):
    original = meta(mod)
    require(len(original) >= 2 and len({l[1] for l in original}) == len(original), "two distinct layer identities required")
    require(all(l[2] != 0 and l[3] == 0 for l in original), "nonzero-strength ordinary layers required")
    baseline = native_snapshot(obj)
    effects = {}
    for i, row in enumerate(original):
        try:
            mod.sculpt_layers[i].strength = 0.0
            require(mod.sculpt_layers[i].strength == 0.0, "strength write rejected")
            effects[str(row[1])] = native_snapshot(obj)
        finally:
            mod.sculpt_layers[i].strength = row[2]
        restored = native_snapshot(obj)
        require(bitwise_equal(baseline, restored), "layer strength restore changed surface or normals")
        require(meta(mod) == original, "other layer metadata changed during isolation")
    require(meta(mod) == original, "layer metadata changed during isolation")
    return original, baseline, effects

def corr01_isolation(obj, mod):
    original = meta(mod)
    full = native_snapshot(obj)
    try:
        for layer in mod.sculpt_layers:
            layer.strength = 0.0
        require(all(l.strength == 0.0 for l in mod.sculpt_layers), "base mute refused")
        base = native_snapshot(obj)
        solo = {}
        for i, row in enumerate(original):
            mod.sculpt_layers[i].strength = row[2]
            require(mod.sculpt_layers[i].strength == row[2], "solo strength refused")
            solo[str(row[1])] = native_snapshot(obj)
            mod.sculpt_layers[i].strength = 0.0
        require(all(l.strength == 0.0 for l in mod.sculpt_layers), "solo mute refused")
    finally:
        for i, row in enumerate(original):
            mod.sculpt_layers[i].strength = row[2]
    require(meta(mod) == original and bitwise_equal(full, native_snapshot(obj)),
            "CORR01 isolation restoration failed")
    return base, solo

def corr01_strength_variants(obj, mod):
    original = meta(mod)
    full = native_snapshot(obj)
    variants = {}
    unsupported = []
    patterns = {
        "negative": [-row[2] for row in original],
        "mixed": [0.0 if i % 3 == 0 else
                  -row[2] if i % 3 == 1 else row[2]*0.5
                  for i,row in enumerate(original)],
    }
    try:
        for name, weights in patterns.items():
            for i, weight in enumerate(weights):
                mod.sculpt_layers[i].strength = weight
            if any(not math.isclose(l.strength,weight,rel_tol=1e-6,abs_tol=1e-7)
                   for l,weight in zip(mod.sculpt_layers,weights)):
                unsupported.append(name)
            else:
                variants[name] = native_snapshot(obj)
    finally:
        for i,row in enumerate(original):
            mod.sculpt_layers[i].strength = row[2]
    require(meta(mod) == original and bitwise_equal(full,native_snapshot(obj)),
            "strength variant restoration failed")
    original_visibility = [bool(l.visible) for l in mod.sculpt_layers]
    try:
        for i,layer in enumerate(mod.sculpt_layers):
            layer.visible = i % 2 == 0
        if [bool(l.visible) for l in mod.sculpt_layers] != [i % 2 == 0 for i in range(len(original))]:
            unsupported.append("visibility")
        else:
            variants["visibility"] = native_snapshot(obj)
    finally:
        for layer, visible in zip(mod.sculpt_layers,original_visibility):
            layer.visible = visible
    require([bool(l.visible) for l in mod.sculpt_layers] == original_visibility and
            meta(mod)==original and bitwise_equal(full,native_snapshot(obj)),
            "visibility variant restoration failed")
    return variants, unsupported

def contribution(full, muted):
    require(len(full[0]) == len(muted[0]) and full[1] == muted[1], "layer topology mismatch")
    return array("d", (a-b for a,b in zip(full[0], muted[0]))), full[1]

def peak_memory():
    if os.name == "nt":
        import ctypes as c
        from ctypes import wintypes as w
        class PMC(c.Structure):
            _fields_ = [("cb", w.DWORD), ("PageFaultCount", w.DWORD)] + [(n,c.c_size_t) for n in
                ("PeakWorkingSetSize","WorkingSetSize","QuotaPeakPagedPoolUsage","QuotaPagedPoolUsage",
                 "QuotaPeakNonPagedPoolUsage","QuotaNonPagedPoolUsage","PagefileUsage","PeakPagefileUsage")]
        pm = PMC()
        pm.cb = c.sizeof(pm)
        kernel = c.windll.kernel32
        kernel.GetCurrentProcess.restype = w.HANDLE
        get_info = c.windll.psapi.GetProcessMemoryInfo
        get_info.argtypes = [w.HANDLE, c.POINTER(PMC), w.DWORD]
        get_info.restype = w.BOOL
        if get_info(kernel.GetCurrentProcess(), c.byref(pm), pm.cb):
            return int(pm.PeakWorkingSetSize)
        return None
    import resource
    return int(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss * (1 if sys.platform=="darwin" else 1024))

def worker(args):
    import bpy
    expected_commit, _ = native_identity(args)
    require(bpy.app.background and re.fullmatch(r"[0-9a-f]{7,40}",bpy.app.build_hash.decode()) and expected_commit.startswith(bpy.app.build_hash.decode()), "native identity mismatch")
    bpy.ops.wm.open_mainfile(filepath=str(args.fixture), load_ui=False)
    obj = bpy.data.objects[args.object]
    require(obj.type == "MESH" and obj.mode == "OBJECT" and len(obj.modifiers) == 1 and obj.modifiers[0].type == "MULTIRES", "ordinary single Multires mesh required")
    for other in bpy.context.selected_objects:
        other.select_set(False)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    mod = obj.modifiers[0]
    level = mod.total_levels
    require(0 < level < 7, "unsupported source level")
    mod.levels = level
    source_meta = meta(mod)
    source_visibility = [bool(l.visible) for l in mod.sculpt_layers]
    before_mask = masks(obj)
    checks = {}
    if args.kind == "populated":
        original, surface, effects = layers(obj, mod)
        corr_base, corr_solo = corr01_isolation(obj, mod)
        variants, unsupported = corr01_strength_variants(obj, mod)
        checks["nonempty_evaluated_contributions"] = check(all(delta(surface,v)["max"] > args.co_tol for v in effects.values()), effects={k:delta(surface,v) for k,v in effects.items()})
    start = time.perf_counter()
    finished(bpy.ops.object.multires_subdivide(modifier=mod.name), "subdivide")
    seconds = time.perf_counter() - start
    require(mod.total_levels == level+1, "subdivision level mismatch")
    mod.levels = level+1
    mod.sculpt_levels = level+1
    after = native_snapshot(obj)
    checks["metadata"] = check(source_meta == meta(mod))
    checks["visibility_metadata"] = check(source_visibility == [bool(l.visible) for l in mod.sculpt_layers])
    after_mask = masks(obj)
    checks["base_mask"] = unknown("no base mask RNA attribute") if before_mask is None else check(before_mask == after_mask)
    if args.kind == "populated":
        mod.levels = level
        orig2, surf2, eff2 = layers(obj, mod)
        corr_base2, corr_solo2 = corr01_isolation(obj, mod)
        variants2, unsupported2 = corr01_strength_variants(obj, mod)
        for name in set(variants) | set(variants2) | set(unsupported) | set(unsupported2):
            if name in unsupported or name in unsupported2:
                checks["corr01/strength/"+name] = unknown("requested weights not accepted by RNA")
            else:
                checks["corr01/strength/"+name] = guarded(lambda name=name: check(delta(variants[name],variants2[name])["max"] <= args.co_tol, metrics=delta(variants[name],variants2[name])))
        del variants, variants2
        checks["corr01/base"] = guarded(lambda: check(delta(corr_base,corr_base2)["max"] <= args.co_tol, metrics=delta(corr_base,corr_base2)))
        for uid in corr_solo:
            checks["corr01/solo/"+uid] = guarded(lambda uid=uid: check(delta(corr_solo[uid],corr_solo2[uid])["max"] <= args.co_tol, metrics=delta(corr_solo[uid],corr_solo2[uid])))
            checks["corr01/solo_minus_base/"+uid] = guarded(lambda uid=uid: check(delta(contribution(corr_solo[uid],corr_base),contribution(corr_solo2[uid],corr_base2))["max"] <= args.co_tol, metrics=delta(contribution(corr_solo[uid],corr_base),contribution(corr_solo2[uid],corr_base2))))
        del corr_base, corr_base2, corr_solo, corr_solo2
        checks["corr01/indexed_topology"] = check(surface[1] == surf2[1] and len(surface[0]) == len(surf2[0]), scope="evaluated mesh only")
        checks["corr01/native_retained_samples"] = unknown("native corner/grid identity mapping not exposed by evaluated mesh RNA")
        checks["common_level_surface"] = guarded(lambda: check(delta(surface,surf2)["max"] <= args.co_tol, metrics=delta(surface,surf2)))
        for k in effects:
            checks["isolated_layer/"+k] = guarded(lambda k=k: check(k in eff2 and delta(effects[k],eff2[k])["max"] <= args.co_tol, metrics=delta(effects[k],eff2[k])))
        for k in effects:
            checks["contribution/"+k] = guarded(lambda k=k: check(k in eff2 and delta(contribution(surface,effects[k]),contribution(surf2,eff2[k]))["max"] <= args.co_tol, metrics=delta(contribution(surface,effects[k]),contribution(surf2,eff2[k]))))
        mod.levels = level+1
        _, high_surface, high_effects = layers(obj, mod)
        manifest = {}
        for k, muted in high_effects.items():
            values, topology = contribution(high_surface, muted)
            filename = "layer_"+hashlib.sha256(k.encode()).hexdigest()+".f64"
            path = args.receipt.parent/filename
            with path.open("wb") as stream:
                values.tofile(stream)
            manifest[k] = {"file":filename,"sha256":digest(path),"topology":topology,"components":len(values)}
            del values
        write(args.receipt.parent/"layer_manifest.json",manifest)
        del surface, surf2, eff2
        checks["high_layer_identity"] = check(set(high_effects) == set(effects))
        checks["high_nonempty_contributions"] = check(all(delta(high_surface,v)["max"] > args.co_tol for v in high_effects.values()))
        checks["high_restore"] = check(bitwise_equal(after,high_surface))
    dest = args.receipt.parent/"roundtrip.blend"
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(dest)), "save")
    finished(bpy.ops.wm.open_mainfile(filepath=str(dest),load_ui=False), "reopen")
    obj = bpy.data.objects[args.object]
    mod = obj.modifiers[0]
    reopened = native_snapshot(obj)
    checks["reopen_surface"] = guarded(lambda: check(delta(after,reopened)["max"] == 0, metrics=delta(after,reopened)))
    checks["reopen_normals"] = guarded(lambda: check(normal_delta(after,reopened)["max"] <= args.normal_tol, metrics=normal_delta(after,reopened)))
    checks["reopen_metadata"] = check(meta(mod) == source_meta)
    checks["reopen_visibility_metadata"] = check(source_visibility == [bool(l.visible) for l in mod.sculpt_layers])
    if args.kind == "populated":
        reopened_meta, reopened_full, reopened_effects = layers(obj, mod)
        checks["reopen_layer_identity"] = check(reopened_meta == source_meta and set(reopened_effects) == set(high_effects))
        for key in high_effects:
            if key not in reopened_effects:
                checks["reopen_contribution/"+key] = check(False, reason="missing layer identity")
                continue
            checks["reopen_contribution/"+key] = guarded(lambda key=key: check(
                delta(contribution(high_surface,high_effects[key]),contribution(reopened_full,reopened_effects[key]))["max"] <= args.co_tol,
                metrics=delta(contribution(high_surface,high_effects[key]),contribution(reopened_full,reopened_effects[key]))))
            checks["reopen_muted_normals/"+key] = guarded(lambda key=key: check(
                normal_delta(high_effects[key],reopened_effects[key])["max"] <= args.normal_tol,
                metrics=normal_delta(high_effects[key],reopened_effects[key])))
        checks["reopen_layer_restore"] = check(meta(mod) == source_meta and bitwise_equal(reopened,native_snapshot(obj)))

    checks["reopen_base_mask"] = unknown("no base mask RNA attribute") if after_mask is None else check(masks(obj)==after_mask)
    # Native cross-process comparison payload (not raw multires storage).
    with (args.receipt.parent/"coordinates.f32").open("wb") as stream:
        after[0].tofile(stream)
    with (args.receipt.parent/"normals.f32").open("wb") as stream:
        after[2].tofile(stream)
    write(args.receipt, {"checks":checks,"build_hash":bpy.app.build_hash.decode(),"level":level+1,
                         "seconds":seconds,"peak_working_set_bytes":peak_memory(),"topology":after[1],
                         "vertices":len(after[0])//3,"requested_flags":{k:v for k,v in os.environ.items() if k.startswith(P)}})

def native_identity(args):
    if args.native_commit or args.native_sha256:
        require(args.native_commit and args.native_sha256 and
                re.fullmatch(r"[0-9a-f]{40}", args.native_commit) and
                re.fullmatch(r"[0-9a-f]{64}", args.native_sha256),
                "explicit build requires full lowercase commit and executable SHA256")
        return args.native_commit, args.native_sha256
    return NATIVE_BUILDS[args.native_build]

def native(args, out, report, seed, records):
    exe = args.blender.resolve(strict=True)
    native_commit, native_digest = native_identity(args)
    require(digest(exe)==native_digest, "native binary digest mismatch")
    report["native_identity"] = {"commit":native_commit,"sha256":native_digest,"profile":args.native_build}
    baseline = records["P00_REFERENCE_00"]["requested_flags"]
    optimized = records["P03_V07_V10_00"]["requested_flags"]
    dense = records["P06_DENSE_TANGENT_00"]["requested_flags"]
    scratch = records["P05_SUPPORT_SCRATCH_00"]["requested_flags"]
    def run(name, fixture, obj, flags, threads, kind):
        case = out/name
        case.mkdir()
        original_hash = digest(fixture)
        local = case/"input.blend"
        import shutil
        shutil.copy2(fixture, local)
        require(digest(local)==original_hash,"fixture copy mismatch")
        env = {k:v for k,v in os.environ.items() if not k.upper().startswith(("BLENDER_","BSE_","T153","T13_","T15_","T12_","T09_","AUDIT17_"))}
        for key, val in (("BLENDER_USER_CONFIG","config"),("BLENDER_USER_SCRIPTS","scripts"),("BLENDER_USER_DATAFILES","datafiles"),("TMP","tmp"),("TEMP","tmp"),("TMPDIR","tmp")):
            (case/val).mkdir(exist_ok=True)
            env[key]=str(case/val)
        env.update(flags)
        env[P+"PROFILE"]="1"
        cmd=[str(exe),"--background","--factory-startup","--disable-autoexec","--threads",str(threads),"--python-exit-code","19","--python",str(Path(__file__).resolve()),"--","--worker","--native-build",args.native_build,"--fixture",str(local),"--object",obj,"--kind",kind,"--receipt",str(case/"receipt.json"),"--co-tol",str(args.co_tol),"--normal-tol",str(args.normal_tol)]
        if args.native_commit:
            cmd += ["--native-commit", native_commit, "--native-sha256", native_digest]
        with (case/"process.log").open("wb") as log:
            proc=subprocess.run(cmd,cwd=case,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=args.timeout)
        require(digest(fixture)==original_hash and digest(exe)==native_digest,"input or executable changed")
        require(proc.returncode==0, f"{name}: worker exit {proc.returncode}")
        r=json.loads((case/"receipt.json").read_text())
        require(re.fullmatch(r"[0-9a-f]{7,40}",r["build_hash"]) and native_commit.startswith(r["build_hash"]),"worker build mismatch")
        v=array("f")
        with (case/"coordinates.f32").open("rb") as stream:
            v.fromfile(stream,3*r["vertices"])
            require(not stream.read(1),"unexpected coordinate payload size")
        require(all(math.isfinite(x) for x in v),"nonfinite receipt")
        normals=array("f")
        with (case/"normals.f32").open("rb") as stream:
            normals.fromfile(stream,3*r["vertices"])
            require(not stream.read(1),"unexpected normal payload size")
        require(all(math.isfinite(x) for x in normals),"nonfinite normal receipt")
        return r,(v,r["topology"],normals),marker_checks((case/"process.log").read_text(errors="replace"),flags)
    c=report["C"]["checks"]; d=report["D"]["checks"]; e=report["E"]["checks"]
    profiles = (("serial",baseline,1),("parallel",baseline,args.threads),("optimized",optimized,args.threads),("dense",dense,args.threads),("scratch",scratch,args.threads))
    if args.h3:
        def flags(*names):
            return {P+name:"1" for name in names}
        owner = flags("GRID_OWNER_V06")
        deps = flags("COARSE_REUSE_V02","REGIONAL_V03","COMBINED_V05","GRID_OWNER_V06")
        detail = {**deps, **flags("DETAIL_CACHE_V08")}
        profiles = (
            ("serial",baseline,1),
            ("parallel",baseline,args.threads),
            ("owner",{**baseline,**owner},args.threads),
            ("last_writer",{**baseline,**owner,**flags("LAST_WRITER_V07")},args.threads),
            ("detail",{**baseline,**detail},args.threads),
            ("shadow",{**baseline,**detail,**flags("DETAIL_VERIFY_V08")},args.threads),
            ("detail_xyz",{**baseline,**detail,**flags("ORIGINAL_XYZ_V08")},args.threads),
            ("scratch",{**baseline,**deps,**flags("SUPPORT_SCRATCH_V10")},args.threads),
            ("cumulative",{**optimized,**deps},args.threads))
        report["h3_profiles"] = [{"name":name,"flags":f,"threads":t} for name,f,t in profiles]
    if args.h4:
        deps = {P+name:"1" for name in ("COARSE_REUSE_V02","REGIONAL_V03","COMBINED_V05","GRID_OWNER_V06","DETAIL_CACHE_V08","LAST_WRITER_V07")}
        cumulative = {**optimized, **deps}
        profiles = (
            ("serial",baseline,1),
            ("parallel",baseline,args.threads),
            ("owner",{**baseline,P+"GRID_OWNER_V06":"1"},args.threads),
            ("cumulative",cumulative,args.threads),
            ("cumulative_shadow",{**cumulative,P+"DETAIL_VERIFY_V08":"1"},args.threads))
        report["h4_profiles"] = [{"name":name,"flags":f,"threads":t} for name,f,t in profiles]
    oracle=None
    for repeat in range(args.repeats):
        for label, flags, threads in profiles:
            name=f"C_{label}_{repeat}"
            try:
                r,s,m=run(name,seed,"FULLTEST01",flags,threads,"geometry")
                if oracle is None and label=="serial":
                    oracle=s
                require(oracle is not None,"serial oracle unavailable")
                c[name+"/exact"]=guarded(lambda: check(bitwise_equal(oracle,s),metrics=delta(oracle,s)))
                c[name+"/numeric_topology"]=guarded(lambda: check(delta(oracle,s)["max"]<=args.co_tol,metrics=delta(oracle,s)))
                c[name+"/normals"]=guarded(lambda: check(normal_delta(oracle,s)["max"]<=args.normal_tol,metrics=normal_delta(oracle,s)))
                d.update({name+"/"+k:v for k,v in m.items()})
                e.update({name+"/"+k:v for k,v in r["checks"].items() if "mask" in k or "reopen" in k or k == "metadata"})
            except Exception as exc:
                c[name]=check(False,error=repr(exc))
    c["isolated_serial_parallel"]=check(all(c.get(f"C_{label}_{i}/numeric_topology",{}).get("status")=="PASS" for i in range(args.repeats) for label in ("serial","parallel")),scope="thread-count isolation; not proof of actual scheduling")
    c["isolated_serial_parallel_exact"]=check(all(c.get(f"C_{label}_{i}/exact",{}).get("status")=="PASS" for i in range(args.repeats) for label in ("serial","parallel")),scope="bitwise evaluated coordinates and normals, indexed topology; not raw storage")
    report.update(C=section(c), D=section(d), E=section(e))
    f=report["F"]["checks"]
    if args.populated_fixture:
        profiles = [("F_reference",baseline),("F_optimized",optimized)]
        if args.corr01:
            profiles += [("F_retained_reference",{**baseline,P+"PRESERVE_RETAINED":"1"}),
                         ("F_retained_optimized",{**optimized,P+"PRESERVE_RETAINED":"1"})]
        fixtures = {name:args.populated_fixture.resolve() for name,_ in profiles}
        for step in range(1,args.corr_steps+1):
            oracles = {}
            for profile,flags in profiles:
                name = profile if step == 1 else f"{profile}_step{step}"
                try:
                    r,s,m=run(name,fixtures[profile],args.populated_object,flags,args.threads,"populated")
                    f.update({name+"/"+k:v for k,v in r["checks"].items()})
                    if profile.startswith("F_retained_"):
                        log = (out/name/"process.log").read_text(errors="replace")
                        receipts = re.findall(r"\[SUBDIVIDE_RETAINED_DELTA\] uid=(\d+) grids=(\d+) old=(\d+) new=(\d+) staged=1", log)
                        f[name+"/native_retained_staging"] = unknown("no retained-delta native receipt") if not receipts else check(all(int(g)>0 and int(old)+1==int(new)==r["level"] for _,g,old,new in receipts), scope="staged copy activity, not independent published storage verification", records=receipts)
                    payloads = {}
                    manifest = json.loads((out/name/"layer_manifest.json").read_text())
                    require(len(manifest) >= 2, "missing layer identities")
                    for uid, entry in manifest.items():
                        expected = "layer_"+hashlib.sha256(uid.encode()).hexdigest()+".f64"
                        require(entry["file"] == expected and entry["topology"] == r["topology"] and entry["components"] == 3*r["vertices"], "invalid layer manifest")
                        p = out/name/expected
                        require(digest(p) == entry["sha256"], "layer payload hash mismatch")
                        values = array("d")
                        with p.open("rb") as stream:
                            values.fromfile(stream, 3*r["vertices"])
                            require(not stream.read(1), "unexpected layer payload size")
                        require(all(math.isfinite(x) for x in values), "nonfinite layer contribution")
                        payloads[uid] = (values, r["topology"])
                    require(len(payloads) >= 2, "missing layer contribution payloads")
                    if profile.startswith("F_retained_") and receipts:
                        f[name+"/native_retained_layer_coverage"] = check(len(receipts)==len(payloads) and {uid for uid,_,_,_ in receipts}==set(payloads), scope="native staged layer UID coverage only")
                    retained = profile.startswith("F_retained_")
                    family = "retained" if retained else "legacy_semantics"
                    if profile.endswith("_reference"):
                        oracles[family] = (payloads, s)
                    else:
                        require(family in oracles, "matching semantic reference unavailable")
                        layer_oracle, surface_oracle = oracles[family]
                        prefix = "cross_profile" if name == "F_optimized" else name+"/cross_profile"
                        f[prefix+"_surface"] = guarded(lambda: check(delta(surface_oracle,s)["max"] <= args.co_tol, metrics=delta(surface_oracle,s)))
                        f[prefix+"_normals"] = guarded(lambda: check(normal_delta(surface_oracle,s)["max"] <= args.normal_tol, metrics=normal_delta(surface_oracle,s)))
                        f[prefix+"_layer_identity"] = check(set(layer_oracle) == set(payloads))
                        for key in layer_oracle.keys() & payloads.keys():
                            f[prefix+"/"+key] = guarded(lambda key=key: check(delta(layer_oracle[key],payloads[key])["max"] <= args.co_tol, metrics=delta(layer_oracle[key],payloads[key])))
                    fixtures[profile] = out/name/"roundtrip.blend"
                except Exception as exc:
                    fixtures.pop(profile, None)
                    f[name]=check(False,error=repr(exc))
        f["populated_data"]=check(all(f.get((profile if step==1 else f"{profile}_step{step}")+"/nonempty_evaluated_contributions",{}).get("status")=="PASS" for step in range(1,args.corr_steps+1) for profile,_ in profiles))
    report["F"]=section(f)
    if args.lion_fixture:
        g={}; samples={"reference":[],"optimized":[]}
        g_oracle=None
        retained = {P+"PRESERVE_RETAINED":"1"} if args.corr01 else {}
        report["G_semantics"] = "retained" if retained else "legacy"
        for i in range(args.repeats+1):
            pairs=[("reference",{**baseline,**retained}),("optimized",{**optimized,**retained})]
            for label,flags in (pairs if i%2==0 else pairs[::-1]):
                name=f"G_{label}_{i}"
                try:
                    r,s,m=run(name,args.lion_fixture.resolve(),args.lion_object,flags,args.threads,"benchmark")
                    g[name]=check(all(r["checks"][k]["status"]=="PASS" for k in ("metadata","reopen_surface","reopen_normals","reopen_metadata")), seconds=r["seconds"], vertices=r["vertices"], peak_working_set_bytes=r["peak_working_set_bytes"], warmup=i==0)
                    for key in ("base_mask", "reopen_base_mask"):
                        g[name+"/"+key] = r["checks"][key]
                    if g_oracle is None:  # first run is the reference warm-up
                        g_oracle=s
                    g[name+"/numeric_topology"]=guarded(lambda: check(delta(g_oracle,s)["max"]<=args.co_tol,metrics=delta(g_oracle,s)))
                    g[name+"/normals"]=guarded(lambda: check(normal_delta(g_oracle,s)["max"]<=args.normal_tol,metrics=normal_delta(g_oracle,s)))
                    if i:
                        samples[label].append(r)
                except Exception as exc:
                    g[name]=check(False,error=repr(exc))
        if all(len(x)==args.repeats for x in samples.values()):
            timings={k:statistics.median(r["seconds"] for r in v) for k,v in samples.items()}
            g["timing"]=check(all(math.isfinite(v) and v>0 for v in timings.values()), medians=timings,speedup=timings["reference"]/timings["optimized"])
            memory={k:[r["peak_working_set_bytes"] for r in v] for k,v in samples.items()}
            g["peak_working_set"]=check(True,samples=memory,scope="whole worker process including Python snapshots and file IO; not subdivision-only peak") if all(x for v in memory.values() for x in v) else unknown("peak working set unavailable",samples=memory)
        else:
            g["timing"]=unknown("missing repetitions")
        g["VRAM"]=unknown("no native GPU telemetry")
        report["G"]=section(g)

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--fix02",type=Path)
    ap.add_argument("--audit03",type=Path)
    ap.add_argument("--out",type=Path)
    ap.add_argument("--blender",type=Path)
    ap.add_argument("--native-build",choices=tuple(NATIVE_BUILDS),default="fix02")
    ap.add_argument("--native-commit",help="Pinned full source commit for a new build")
    ap.add_argument("--native-sha256",help="Pinned executable SHA256 for a new build")
    ap.add_argument("--corr-steps",type=int,default=1,help="Successive populated-fixture subdivision steps (1–3)")
    ap.add_argument("--populated-fixture",type=Path)
    ap.add_argument("--populated-object")
    ap.add_argument("--lion-fixture",type=Path)
    ap.add_argument("--lion-object")
    ap.add_argument("--corr01",action="store_true",help="Compare requested retained-sample preservation on populated fixtures")
    ap.add_argument("--h4",action="store_true",help="Run cumulative V08 shadow and V06 thread comparison")
    ap.add_argument("--h3",action="store_true",help="Run nine targeted native profiles with explicit V06 dependencies")
    ap.add_argument("--threads",type=int,default=8)
    ap.add_argument("--repeats",type=int,default=3)
    ap.add_argument("--timeout",type=int,default=1200)
    ap.add_argument("--co-tol",type=float,default=1e-6)
    ap.add_argument("--normal-tol",type=float,default=1e-5)
    ap.add_argument("--worker",action="store_true",help=argparse.SUPPRESS)
    ap.add_argument("--fixture",type=Path,help=argparse.SUPPRESS)
    ap.add_argument("--object",help=argparse.SUPPRESS)
    ap.add_argument("--kind",help=argparse.SUPPRESS)
    ap.add_argument("--receipt",type=Path,help=argparse.SUPPRESS)
    args=ap.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    require(all(math.isfinite(x) and x>0 for x in (args.co_tol,args.normal_tol)), "invalid tolerance")
    if args.worker:
        worker(args)
        return 0
    require(args.fix02 and args.audit03 and args.out,"archives and output required")
    require(args.threads>=2 and args.repeats>=2 and args.timeout>0 and 1<=args.corr_steps<=3,"invalid execution parameters")
    require(args.corr_steps==1 or (args.corr01 and args.populated_fixture), "multiple steps require CORR01 populated fixture")
    native_identity(args)
    require(not args.populated_fixture or (args.blender and args.populated_object),"populated fixture requires Blender and object name")
    require(not args.lion_fixture or (args.blender and args.lion_object),"lion fixture requires Blender and object name")
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=False)
    report={"schema":"bse.fulltest01.audit04/1","build":BUILD,"production_qualification":False,
            "coordinate_tolerance":args.co_tol,"normal_tolerance":args.normal_tol,
            "status":"INCOMPLETE"}
    write(out/"AUDIT04.json",report)
    try:
        seed,records=offline(args,out,report)
        write(out/"AUDIT04.json",report)
        if args.blender:
            native(args,out,report,seed,records)
    except Exception as exc:
        report["execution_error"]=repr(exc)
    states=[report.get(k,{}).get("status","NOT_OBSERVABLE") for k in "CDEFG"]
    report["status"]="FAIL" if "execution_error" in report or "FAIL" in states else "PASS" if all(s=="PASS" for s in states) else "INCOMPLETE"
    write(out/"AUDIT04.json",report)
    return {"PASS":0,"FAIL":1,"INCOMPLETE":2}[report["status"]]

if __name__=="__main__":
    sys.exit(main())
