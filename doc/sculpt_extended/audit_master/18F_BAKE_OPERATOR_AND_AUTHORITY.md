# 18F — Resolve multipass ambiguity
BUILD10 source 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d, multires_bake.cc lines 3614–3893. RE_multires_bake_passes accepts 1–8 passes, Normal/Scalar/Vector, common base/modifier/shrinkwrap and finite identical mapping matrix, distinct output images across passes, total level <=13. Builds one CCG and shared reference mesh. Pass loop is sequential (3833–3849), not simultaneous map execution. Raster face processing and pixel normalization use threading::parallel_for (2136,3003). Optional reference reuse for adjacent compatible passes, normal retirement after last consumer, optional evaluator detach. Private prepared raster API single-use, rejects original mesh/modifier/shrinkwrap pointers and incompatible type/space/low-res settings; preparation rejects correction stage and unsupported L0 ownership. No proof of 100M qualification or atomic rollback of prior completed images on later failure. Cancellation and output publication need operator-level review.
ANG02 exact bounded upload helper call absent in inspected target edge-factor files; ANG03 research adapters absent in inspected target remesh files. ANG01 target order verified in 18D. Do not equate research branch source with release admission.
## Operator/header probes
```json
[
  {
    "path": "source/blender/editors/object/object_bake.cc",
    "blob": "6c558574b8f9693106f9d71bcdf38f2c180d57c1",
    "matches": [
      {
        "line": 106,
        "l": "    RE_multires_bake_prepared_free(prepared);"
      },
      {
        "line": 735,
        "l": "      data->prepared.reset(RE_multires_bake_prepare(prepare));"
      },
      {
        "line": 798,
        "l": "                             RE_multires_bake_prepared(bake, *data.prepared) :"
      },
      {
        "line": 982,
        "l": "static bool multiresbake_batch_image_valid(Image &image)"
      },
      {
        "line": 1006,
        "l": "static wmOperatorStatus multiresbake_multipass_exec(bContext *C, wmOperator *op)"
      },
      {
        "line": 1036,
        "l": "    BKE_report(op->reports, RPT_ERROR, \"Multipass requires faces with material image destinations\");"
      },
      {
        "line": 1087,
        "l": "            (!pass_images.contains(image) && !multiresbake_batch_image_valid(*image)))"
      },
      {
        "line": 1138,
        "l": "  const bool ok = RE_multires_bake_passes(passes.as_mutable_span());"
      },
      {
        "line": 1141,
        "l": "    BKE_report(op->reports, RPT_ERROR, \"Multipass failed; earlier maps may have been updated\");"
      },
      {
        "line": 1147,
        "l": "static wmOperatorStatus multiresbake_multipass_invoke(bContext *C, wmOperator *op, const wmEvent *)"
      },
      {
        "line": 1149,
        "l": "  return WM_operator_props_dialog_popup(C, op, 500, \"Bake Multires Multipass\", \"Bake\", false,"
      },
      {
        "line": 1153,
        "l": "void OBJECT_OT_bake_multires_multipass(wmOperatorType *ot)"
      },
      {
        "line": 1155,
        "l": "  ot->name = \"Bake Multires Multipass\";"
      },
      {
        "line": 1157,
        "l": "  ot->idname = \"OBJECT_OT_bake_multires_multipass\";"
      },
      {
        "line": 1158,
        "l": "  ot->exec = multiresbake_multipass_exec;"
      },
      {
        "line": 1159,
        "l": "  ot->invoke = multiresbake_multipass_invoke;"
      }
    ]
  },
  {
    "path": "source/blender/render/RE_multires_bake.h",
    "blob": "6301d0032b849ee7e0bcb1dc6e344aa91194bfac",
    "matches": [
      {
        "line": 76,
        "l": "MultiresBakePrepared *RE_multires_bake_prepare(MultiresBakeRender &bake);"
      },
      {
        "line": 79,
        "l": "bool RE_multires_bake_prepared(MultiresBakeRender &bake, MultiresBakePrepared &prepared);"
      },
      {
        "line": 80,
        "l": "void RE_multires_bake_prepared_free(MultiresBakePrepared *prepared);"
      },
      {
        "line": 90,
        "l": "/** Synchronous, invocation-local multipass backend (maximum eight passes)."
      },
      {
        "line": 96,
        "l": "bool RE_multires_bake_passes(MutableSpan<MultiresBakeRender> passes);"
      }
    ]
  },
  {
    "path": "source/blender/editors/object/object_bake_api.cc",
    "blob": "039b2e72aedd2a532364fc3f29c650ab218bfaf5",
    "matches": []
  }
]
```
No production edits. Native reports and actual operator execution still required.
