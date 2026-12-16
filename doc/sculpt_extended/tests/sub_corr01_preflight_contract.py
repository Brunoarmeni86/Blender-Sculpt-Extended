# SPDX-License-Identifier: GPL-2.0-or-later
"""Source-level regression for the fail-closed SUB-CORR01 preflight.

Run from any directory: python doc/sculpt_extended/tests/sub_corr01_preflight_contract.py
This is NOT a substitute for compiling Blender or running native integration tests.
"""
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern/multires_reshape.cc"


def test_compensated_preflight() -> None:
    text = SOURCE.read_text(encoding="utf-8")
    start = text.index("void multiresModifier_subdivide_to_level(")
    end = text.index("/* Publish before initializing HR companion masters", start)
    entry = text[start:end]
    guard = entry.index("if (bke::multires_layers::correction_stage_present(*mmd))")
    compensated = entry[guard:]
    checks = [
        "inspect_storage(*mmd, *mesh, true)",
        "inventory.rejected",
        "Binding::Matched",
        "separate_source_ownership_valid(*mesh, *mmd)",
        "axis_stage_valid(layer)",
        "residual_stage_valid(layer)",
        "correction-aware rebase required",
    ]
    for check in checks:
        assert check in compensated, f"Missing SUB-CORR01 check: {check}"
    assert compensated.index("inspect_storage(") < compensated.index("separate_source_ownership_valid(")
    assert compensated.index("separate_source_ownership_valid(") < compensated.index("axis_stage_valid(")
    assert compensated.index("axis_stage_valid(") < compensated.index("correction-aware rebase required")
    assert "return;" in compensated.split("correction-aware rebase required", 1)[1]
    # The existing ordinary route remains after the early-return correction gate.
    assert "multires_flush_sculpt_updates(object)" in text[end:]
    assert "multires_subdivide_compact_layers(object, mmd, top_level, mode)" in text[end:]


if __name__ == "__main__":
    test_compensated_preflight()
    print("SUB-CORR01 source contract: PASS (static only)")
