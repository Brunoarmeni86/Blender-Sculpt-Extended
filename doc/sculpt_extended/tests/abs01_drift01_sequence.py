"""Deterministic edit streams; each item changes exactly one property."""
import random
import hashlib
import json

MODES = ("POSITIVE", "SIGNED", "ZERO", "VISIBILITY", "MIXED")
CHECKPOINTS = (100, 1000, 10000)

def sequence(mode, count, seed=19012026):
    if mode not in MODES or count not in CHECKPOINTS:
        raise ValueError("unsupported campaign")
    rng = random.Random(seed)
    weight, visible = 1.0, True
    for i in range(1, count + 1):
        kind = mode
        if mode == "MIXED":
            kind = ("POSITIVE", "SIGNED", "ZERO", "VISIBILITY")[rng.randrange(4)]
        if kind == "VISIBILITY":
            visible = not visible
            yield dict(step=i, property="visible", value=visible)
        else:
            pool = {"POSITIVE": (0.125, 0.375, 0.75, 1.0, 1.5),
                    "SIGNED": (-1.5, -0.75, -0.125, 0.125, 0.75, 1.0),
                    "ZERO": (0.0, -0.75, 0.75)}[kind]
            choices = tuple(v for v in pool if v != weight)
            weight = choices[rng.randrange(len(choices))]
            yield dict(step=i, property="strength", value=weight)

def restoration(weight, visible):
    if weight != 1.0:
        yield dict(property="strength", value=1.0)
    if not visible:
        yield dict(property="visible", value=True)

def fingerprint(edits):
    return hashlib.sha256(json.dumps(list(edits), sort_keys=True,
                                    separators=(",", ":")).encode("ascii")).hexdigest()

def self_test():
    for mode in MODES:
        full = list(sequence(mode, 10000))
        for count in CHECKPOINTS:
            assert list(sequence(mode, count)) == full[:count]
        state = dict(strength=1.0, visible=True)
        for i, edit in enumerate(full, 1):
            assert edit["step"] == i
            key = edit["property"]
            assert state[key] != edit["value"]
            state[key] = edit["value"]
        for edit in restoration(state["strength"], state["visible"]):
            state[edit["property"]] = edit["value"]
        assert state == dict(strength=1.0, visible=True)
        print(mode, fingerprint(full))

if __name__ == "__main__":
    self_test()
