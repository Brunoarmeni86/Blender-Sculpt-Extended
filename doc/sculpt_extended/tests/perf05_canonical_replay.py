"""Diagnostic only: independent reopen repeatability and spatial residual localization."""
import json
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def changed(p, q):
    return (p.view("<u4") != q.view("<u4")).any(axis=-1)


def residual_support(initial, edited, live, fine, reopen, replay, saved=None):
    import numpy as np
    from audit03_surface_compare import load_surface
    paths = (initial, edited, live, fine, reopen, replay) + ((saved,) if saved is not None else ())
    layouts, data = zip(*(load_surface(p) for p in paths))
    require(all(v == layouts[0] for v in layouts), "Mismatched surface layouts")
    _, grids, area, count = layouts[0]
    totals = dict(samples=count, stroke_support=0, live_to_fine=0, live_to_reopen=0,
                  residual_outside_stroke_support=0, residual_on_protected=0,
                  canonical_repeat_diff=0, fine_vs_reopen=0, residual_on_boundary=0)
    totals.update(shared_live_residual=0, fine_only_residual=0, reopen_only_residual=0,
                  shared_residual_different_bits=0)
    if saved is not None:
        totals.update(saved_vs_live=0, saved_to_fine=0, saved_to_reopen=0,
                      saved_reopen_protected=0, saved_reopen_boundary=0)
    side = int(area ** 0.5)
    ix = np.arange(area)
    border = (ix % side == 0) | (ix % side == side-1) | (ix // side == 0) | (ix // side == side-1)
    for start in range(0, grids, 32):
        a,b,c,d,e,f = (v[start:start+32] for v in data[:6])
        pa,pb,pc,pd,pe,pf = (v["positions"] for v in (a,b,c,d,e,f))
        require(all(np.isfinite(p).all() for p in (pa,pb,pc,pd,pe,pf)), "Nonfinite position")
        stroke = changed(pa,pb)
        residual = changed(pc,pe)
        protected = (c["masks"] >= 1) | (c["hidden"] != 0)
        values = dict(stroke_support=stroke, live_to_fine=changed(pc,pd),
                      live_to_reopen=residual, residual_outside_stroke_support=residual & ~stroke,
                      residual_on_protected=residual & protected, canonical_repeat_diff=changed(pe,pf),
                      fine_vs_reopen=changed(pd,pe), residual_on_boundary=residual & border)
        fine_residual = changed(pc,pd)
        shared = fine_residual & residual
        values.update(shared_live_residual=shared,
                      fine_only_residual=fine_residual & ~residual,
                      reopen_only_residual=residual & ~fine_residual,
                      shared_residual_different_bits=shared & changed(pd,pe))
        if saved is not None:
            saved_rows = data[6][start:start+32]
            ps = saved_rows["positions"]
            require(np.isfinite(ps).all(), "Nonfinite saved position")
            sr = changed(ps,pe)
            saved_protected = (saved_rows["masks"] >= 1) | (saved_rows["hidden"] != 0)
            values.update(saved_vs_live=changed(ps,pc), saved_to_fine=changed(ps,pd),
                          saved_to_reopen=sr, saved_reopen_protected=sr & saved_protected,
                          saved_reopen_boundary=sr & border)
        for k,v in values.items():
            totals[k] += int(np.count_nonzero(v))
    return totals


def stroke_footprint(check, snapshots, grid_compare):
    """Independent bitwise observed writes; not the native admission footprint."""
    import numpy as np
    from audit03_surface_compare import load_surface
    rows = []
    for i in range(3):
        before = "INITIAL" if i == 0 else "AFTER_" + str(i - 1)
        edited, after = "EDITED_" + str(i), "AFTER_" + str(i)
        labels = (before, edited, after)
        layouts, data = zip(*(load_surface(check / (v + ".mrgeo")) for v in labels))
        require(all(v == layouts[0] for v in layouts), "Stroke surface layout mismatch")
        _, grids, area, count = layouts[0]
        side = int(area ** 0.5)
        index = np.arange(area)
        border = (index % side == 0) | (index % side == side-1) | (index // side == 0) | (index // side == side-1)
        brush_grids, commit_grids = set(), set()
        totals = dict(brush_samples=0, commit_samples=0, commit_outside_brush=0,
                      commit_outside_brush_interior=0, commit_protected=0,
                      brush_protected=0, protected_sites=0)
        for start in range(0, grids, 32):
            a,b,c = (v[start:start+32] for v in data)
            pa,pb,pc = (v["positions"] for v in (a,b,c))
            require(all(np.isfinite(p).all() for p in (pa,pb,pc)), "Nonfinite position")
            brush, commit = changed(pa,pb), changed(pb,pc)
            protected = (a["masks"] >= 1) | (a["hidden"] != 0)
            for x,y in ((a,b),(b,c)):
                require(np.array_equal(x["masks"].view("<u4"), y["masks"].view("<u4")) and
                        np.array_equal(x["hidden"], y["hidden"]), "Protection channel changed")
            brush_grids.update(start+int(j) for j in np.flatnonzero(brush.any(axis=1)))
            commit_grids.update(start+int(j) for j in np.flatnonzero(commit.any(axis=1)))
            masks = dict(brush_samples=brush, commit_samples=commit,
                         commit_outside_brush=commit & ~brush,
                         commit_outside_brush_interior=commit & ~brush & ~border,
                         commit_protected=commit & protected, brush_protected=brush & protected,
                         protected_sites=protected)
            for key, value in masks.items():
                totals[key] += int(np.count_nonzero(value))
        payload = grid_compare(snapshots.get(before), snapshots.get(after))
        require(payload.get("result") == "MEASURED", "Missing per-grid payload evidence")
        payload_grids = {g for _,g in payload["exact_changed"]}
        rows.append(dict(index=i, samples=count, **totals,
                         brush_grids=sorted(brush_grids), commit_grids=sorted(commit_grids),
                         payload_grids=sorted(payload_grids),
                         payload_outside_brush_grids=sorted(payload_grids-brush_grids),
                         commit_outside_brush_grids=sorted(commit_grids-brush_grids),
                         allocation_changed=payload["allocation_changed"],
                         protected_sites_exercised=totals["protected_sites"] > 0,
                         native_footprint_certified=False))
    return rows


def reconstruction_classification(support, repeat_exact, repeat_payload, fine_payload, saved_payload):
    """Distinguish reproducible reconstruction from persistence mismatch.
    This is an observed signature, not proof of the responsible native kernel."""
    if not repeat_exact or not repeat_payload:
        return "REPEAT_OR_PAYLOAD_INCOMPLETE"
    if not fine_payload or not saved_payload:
        return "PAYLOAD_DIFFERENCE_OR_INCOMPLETE"
    if any(k not in support for k in ("saved_vs_live","saved_to_reopen","saved_to_fine",
                                     "fine_vs_reopen","canonical_repeat_diff",
                                     "saved_reopen_protected")):
        return "SAVE_BOUNDARY_INCOMPLETE"
    if support["saved_reopen_protected"]:
        return "PROTECTED_RECONSTRUCTION_DRIFT"
    if support["canonical_repeat_diff"]:
        return "REPLAY_GEOMETRY_MISMATCH"
    if support["saved_vs_live"]:
        return "LIVE_SAVE_BOUNDARY_DIFFERS"
    if (support["saved_to_reopen"] > 0 and
            support["saved_to_fine"] == support["saved_to_reopen"] and
            support["fine_vs_reopen"] == 0):
        return "SHARED_DETERMINISTIC_RECONSTRUCTION_DRIFT"
    if support["saved_to_reopen"] or support["saved_to_fine"] or support["fine_vs_reopen"]:
        return "DISTINCT_RECONSTRUCTION_BOUNDARIES"
    return "OBSERVED_EXACT_BOUNDARIES"


def localization_summary(strokes, boundaries):
    """Report separate observed events, never infer cause or relax exactness."""
    protected = [row["index"] for row in strokes if row["commit_protected"] > 0]
    brush_protected = [row["index"] for row in strokes if row["brush_protected"] > 0]
    complete = all(k in boundaries for k in ("saved_to_reopen","fine_to_reopen","repeat"))
    complete = complete and all(
        v.get("exact_protection") is True and v.get("nonfinite_samples")==0 and
        isinstance(v.get("sample_detail"),dict) for v in boundaries.values())
    return dict(first_protected_commit=protected[0] if protected else None,
                protected_commits=protected,brush_protected_steps=brush_protected,
                boundary_counts={k:v["changed_samples"] for k,v in boundaries.items()},
                protected_counts={k:v["protected_changed"] for k,v in boundaries.items()},
                omitted_details={k:v.get("sample_detail",{}).get("omitted") for k,v in boundaries.items()},
                observation_complete=complete,diagnostic_only=True,production_authority=False)


def staged_commit_localization(strokes, boundaries):
    """First observed EDITED->AFTER difference, not first native arithmetic operation."""
    expected = ("commit_0", "commit_1", "commit_2")
    if [row.get("index") for row in strokes] != [0, 1, 2]:
        return dict(observation_complete=False, first_commit=None,
                    diagnostic_only=True, production_authority=False)
    complete = True
    events = []
    for row, name in zip(strokes, expected):
        v = boundaries.get(name, {})
        detail = v.get("sample_detail", {})
        count = v.get("changed_samples")
        valid = (type(count) is int and count >= 0 and
                 count == row.get("commit_samples") and
                 v.get("protected_changed") == row.get("commit_protected") and
                 v.get("samples") == row.get("samples") and
                 v.get("exact_protection") is True and
                 v.get("nonfinite_samples") == 0 and
                 type(v.get("changed_interior")) is int and
                 type(v.get("changed_boundary")) is int and
                 v["changed_interior"] >= 0 and v["changed_boundary"] >= 0 and
                 v["changed_interior"] + v["changed_boundary"] == count and
                 isinstance(detail.get("records"), list) and
                 type(detail.get("omitted")) is int and detail["omitted"] >= 0 and
                 len(detail["records"]) + detail["omitted"] == count)
        complete = complete and valid
        events.append(dict(index=row["index"], valid=valid, changed=count,
                           interior=v.get("changed_interior"),
                           boundary=v.get("changed_boundary"),
                           protected=v.get("protected_changed"),
                           omitted=detail.get("omitted")))
    first = next((e["index"] for e in events if e["changed"]), None) if complete else None
    return dict(observation_complete=complete, first_commit=first,
                events=events, diagnostic_only=True, production_authority=False)


def analyze_route(root, route, snapshots, grid_compare):
    from audit03_surface_compare import compare, file_sha256
    root = Path(root)
    check = root / (route + "_CHECK")
    a = root / (route + "_REOPEN")
    b = root / (route + "_REOPEN_REPLAY")
    def report(d):
        r = json.loads((d / "native.json").read_text(encoding="utf-8"))
        require(r["result"] == "COMPLETE_REVIEW_REQUIRED", "Native process incomplete")
        return r
    ca, cb = report(a), report(b)
    require(ca["build_hash"] == cb["build_hash"], "Replay binary mismatch")
    require(Path(ca["fixture"]).resolve() == Path(cb["fixture"]).resolve() ==
            (check / "published.blend").resolve(),
            "Reopen source mismatch")
    # Existing comparator captures bounded grid/xy, axis and raw float bits.
    # Run only in the canonical replay diagnostic, outside all timing lanes.
    rep = compare(a / "REOPEN.mrgeo", b / "REOPEN.mrgeo", detail_limit=128)
    fine = compare(check / "LIFECYCLE_FINE.mrgeo", a / "REOPEN.mrgeo", detail_limit=128)
    saved_reopen = compare(check / "AFTER_SAVE.mrgeo", a / "REOPEN.mrgeo", detail_limit=128)
    # Compare persisted channel evidence separately from raw allocation.
    same_channels = ca["reopened"] == cb["reopened"]
    def snap(d):
        return snapshots((d / "stdout.log").read_text(encoding="utf-8", errors="replace"))
    cs, sa, sb = snap(check), snap(a), snap(b)
    grids = dict(repeat=grid_compare(sa.get("REOPEN"), sb.get("REOPEN")),
                 fine=grid_compare(cs.get("LIFECYCLE_FINE"), sa.get("REOPEN")),
                 saved=grid_compare(cs.get("AFTER_SAVE"), sa.get("REOPEN")))
    support = residual_support(check / "INITIAL.mrgeo", check / "EDITED_2.mrgeo",
                               check / "LIFECYCLE_REDO.mrgeo", check / "LIFECYCLE_FINE.mrgeo",
                               a / "REOPEN.mrgeo", b / "REOPEN.mrgeo",
                               saved=check / "AFTER_SAVE.mrgeo")
    # Net cumulative edited support is not the certified dirty/seam footprint.
    # Do not equate spatial overlap with correctness or waive existing failures.
    repeat_exact = rep["exact_geometry"] and rep["exact_protection"] and same_channels
    def equal_payload(row):
        return row.get("result") == "MEASURED" and not row["logical_changed"] and not row["exact_changed"]
    repeat_payload = equal_payload(grids["repeat"])
    fine_payload = equal_payload(grids["fine"])
    saved_payload = equal_payload(grids["saved"])
    if not repeat_exact or not repeat_payload:
        status = "REPLAY_MISMATCH_OR_INCOMPLETE"
    elif not fine_payload or not saved_payload:
        status = "PERSISTENT_PAYLOAD_MISMATCH_OR_INCOMPLETE"
    elif not fine["exact_geometry"] or not fine["exact_protection"]:
        status = "FINE_RECONSTRUCTION_MISMATCH"
    else:
        status = "REPEATABLE_CANONICAL"
    strokes = stroke_footprint(check, cs, grid_compare)
    boundaries = dict(saved_to_reopen=saved_reopen,fine_to_reopen=fine,repeat=rep)
    # FIX02: localize all commits, not only those changing protected sites.
    # Keep raw bit details bounded, aggregate counts exhaustive.
    for row in strokes:
        i=row["index"]
        boundaries["commit_"+str(i)] = compare(
            check / ("EDITED_"+str(i)+".mrgeo"),
            check / ("AFTER_"+str(i)+".mrgeo"),detail_limit=128)
    boundaries["redo_to_fine"] = compare(
        check / "LIFECYCLE_REDO.mrgeo", check / "LIFECYCLE_FINE.mrgeo", detail_limit=128)
    boundaries["redo_to_saved"] = compare(
        check / "LIFECYCLE_REDO.mrgeo", check / "AFTER_SAVE.mrgeo", detail_limit=128)
    localization=localization_summary(strokes,boundaries)
    commit_localization=staged_commit_localization(strokes,boundaries)
    return dict(result=status,
                commit_localization=commit_localization,
                localization=localization, boundary_details=boundaries,
                published_sha256=file_sha256(check / "published.blend"),
                canonical_repeat=rep, fine_vs_canonical=fine, same_reopen_channels=same_channels,
                grids=grids, support=support,
                reconstruction_signature=reconstruction_classification(
                    support,repeat_exact,repeat_payload,fine_payload,saved_payload),
                strokes=strokes,
                repeat_payload_exact=repeat_payload, fine_payload_exact=fine_payload,
                saved_payload_exact=saved_payload,
                diagnostic_only=True, production_authority=False)
