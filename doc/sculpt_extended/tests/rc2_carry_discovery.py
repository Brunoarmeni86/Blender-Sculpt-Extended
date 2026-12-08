"""RC2 Q04C: derive a private pair witness from validated native traces.

No fixture constants, no publication authority, and no persistent state.
"""
import math
import struct


def _key(row):
    return int(row["grid"]), int(row["offset"])


def _triplet(bits):
    words = [int(word, 16) for word in bits.split(",")]
    if len(words) != 3 or any(not 0 <= word <= 0xffffffff for word in words):
        raise ValueError("Invalid float triplet")
    if not all(math.isfinite(struct.unpack(">f", struct.pack(">I", word))[0])
               for word in words):
        raise ValueError("Nonfinite carry payload")
    return words


def derive_pair_manifest(raw, journal, stages, writers):
    """Return one unique compatible pair covering every remaining observation.

    Inputs must first pass the native report audits. A missing, conflicting,
    unsupported, or ambiguous history never grants a replay request.
    """
    if not len(raw) == len(journal) == len(stages) == len(writers):
        raise ValueError("Unpaired discovery history")
    if not raw or any(row is None for row in raw):
        return {"result": "INCONCLUSIVE", "manifest": None, "epochs": []}
    identity = ("layer", "strength", "level", "side", "grids", "corner_id")
    shared = identity[:-1]
    stage_maps = [{_key(row): row for row in group} for group in stages]
    writer_maps = [{_key(row): row for row in group} for group in writers]
    payload_maps = [{_key(row): row for row in group["rows"]} for group in journal]
    pending = [i for i, row in enumerate(raw) if int(row["boundary_after"])]
    if not pending:
        return {"result": "NO_RESIDUAL", "manifest": None, "epochs": []}
    common = None
    epochs = []
    for current in pending:
        r = raw[current]
        if (r["result"] != "IMPROVED_PRIVATE" or int(r["boundary_after"]) != 2
                or int(r["blocked"]) != 2 or int(r["unstable"]) or int(r["unreachable"])):
            return {"result": "UNSUPPORTED_RESIDUAL", "manifest": None, "epochs": epochs}
        aliases = sorted(key for key, row in writer_maps[current].items()
                         if row["status"] == "COMPLETE" and not row["writable"]
                         and row["seed"] == "0" and not row["trial_final_exact"])
        if len(aliases) != 2:
            return {"result": "NO_UNIQUE_PAIR", "manifest": None, "epochs": epochs}
        addresses = {f"{g}:{i}" for g, i in aliases}
        if any(set(writer_maps[current][key]["read"]) != addresses for key in aliases):
            return {"result": "DEPENDENCY_DIFFERS", "manifest": None, "epochs": epochs}
        later = [stage_maps[current][key] for key in aliases]
        target, actual = later[0]["target"], later[0]["trial"].split("/")[0]
        if target == actual or any(row["target"] != target or
                                   set(row["trial"].split("/")) != {actual} for row in later):
            return {"result": "UNSTABLE_TARGET", "manifest": None, "epochs": epochs}
        candidates = {}
        for prior in range(current):
            if raw[prior]["result"] != "EXACT_PRIVATE":
                continue
            if any(key not in mapping for key in aliases for mapping in
                   (stage_maps[prior], writer_maps[prior], payload_maps[prior], payload_maps[current])):
                continue
            before = [payload_maps[prior][key] for key in aliases]
            after = [payload_maps[current][key] for key in aliases]
            if any(row["admitted"] != "1" or row["stage"] == "-" or row["proposal"] == "-"
                   for row in before):
                continue
            if any(a["admitted"] != "0" or a["retained"] != "0" or
                   any(b[k] != a[k] for k in identity) or
                   a["master"] != b["stage"] or a["stage"] != b["stage"] or
                   a["proposal"] != b["stage"] for b, a in zip(before, after)):
                continue
            if any(before[0][k] != before[1][k] for k in shared):
                continue
            if any(int(row["corner_id"]) <= 0 for row in before) or (
                    before[0]["corner_id"] == before[1]["corner_id"]):
                continue
            if any(w["status"] != "COMPLETE" or set(w["read"]) != addresses or
                   set(w["writable"]) != addresses or not w["trial_final_exact"]
                   for w in (writer_maps[prior][key] for key in aliases)):
                continue
            if any(row["target"] != target or set(row["trial"].split("/")) != {target} or
                   set(row["baseline"].split("/")) != {actual}
                   for row in (stage_maps[prior][key] for key in aliases)):
                continue
            changed = [i for i, row in enumerate(before) if row["stage"] != row["proposal"]]
            if len(changed) != 1 or before[changed[0]]["retained"] != "1":
                continue
            b = before[0]
            words = [1, int(b["layer"]), int(b["strength"], 16),
                     int(b["level"]), int(b["side"]), int(b["grids"])]
            for (g, i), row in zip(aliases, before):
                words.extend((g, i, int(row["corner_id"])))
            words.append(changed[0])
            for row in before:
                words.extend(_triplet(row["stage"]))
            words.extend(_triplet(before[changed[0]]["proposal"]))
            words.extend(_triplet(target))
            words.extend(_triplet(actual))
            if len(words) != 28 or any(not 0 <= word <= 0xffffffff for word in words):
                raise ValueError("Invalid carry manifest words")
            manifest = ",".join(f"{word:08x}" for word in words)
            candidates.setdefault(manifest, []).append(prior + 1)
        if len(candidates) != 1:
            return {"result": "NO_UNIQUE_HISTORY", "manifest": None, "epochs": epochs}
        manifest, sources = next(iter(candidates.items()))
        if common is not None and common != manifest:
            return {"result": "CONFLICTING_HISTORY", "manifest": None, "epochs": epochs}
        common = manifest
        epochs.append({"commit": current + 1, "source_commits": sources,
                       "aliases": sorted(addresses)})
    return {"result": "UNIQUE_PAIR", "manifest": common, "epochs": epochs}
