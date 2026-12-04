# SPDX-License-Identifier: GPL-2.0-or-later
"""Source integration gates, not native RNA/CCG parity."""
import unittest
from pathlib import Path
ROOT = Path("source/blender")
def read(path):
    return (ROOT / path).read_text()
class Contract(unittest.TestCase):
    def test_context_and_deferred_guard(self):
        key = read("makesrna/intern/rna_key.cc")
        access = read("makesrna/intern/rna_access.cc")
        for setter in ("value", "slider_min", "slider_max"):
            body = key.split(f"static void rna_ShapeKey_{setter}_set(", 1)[1].split("\n}", 1)[0]
            self.assertIn("rna_shape_key_controls_require_transaction(ptr)", body)
            definition = key.split(f'RNA_def_property(srna, "{setter}", PROP_FLOAT', 1)[1]
            self.assertIn("PROP_NO_DEG_UPDATE", definition.split("RNA_def_property_update", 1)[0])
        for update in ("value_update", "update_minmax"):
            body = key.split(f"static void rna_ShapeKey_{update}(", 1)[1].split("\n}", 1)[0]
            self.assertLess(body.index("rna_shape_key_controls_require_transaction(ptr)"),
                            body.index("rna_Key_update_data("))
            self.assertIn("return;", body.split("rna_Key_update_data(", 1)[0])
        self.assertIn("BKE_animsys_is_copying_to_original()", key)
        self.assertIn("BLI_findindex(&bmain->shapekeys, key)", key)
        self.assertIn("BLI_findindex(&key->block, key_block)", key)
        self.assertIn("rna_shape_key_control_transaction(bmain, ptr, prop->identifier, value)", access)
        bulk = access.split("static int rna_raw_access(", 1)[1]
        self.assertLess(bulk.index("rna_shape_key_controls_require_transaction(ptr)"),
                        bulk.index("memcpy(outp, inp"))
        self.assertIn("RNA_property_float_set_with_main(bmain, ptr, prop, value)", access)
        self.assertIn("RNA_property_float_set_with_main(C ? CTX_data_main(C) : nullptr",
                      read("editors/interface/interface.cc"))
        self.assertIn("button_value_set(but, data->value, C)",
                      read("editors/interface/interface_handlers.cc"))
        self.assertIn("RNA_property_float_set_with_main(C ? CTX_data_main(C) : nullptr",
                      read("python/intern/bpy_rna.cc"))
if __name__ == "__main__":
    unittest.main()
