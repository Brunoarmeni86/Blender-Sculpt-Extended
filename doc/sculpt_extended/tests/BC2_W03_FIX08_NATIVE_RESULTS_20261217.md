# FIX08 native results — 2026-12-17
Archive BC2_NATIVE_FIX08_20261217_230541.zip; build 28ef5e143fea; executable SHA256 581862c1a5e88c651c8ffb87f4840adbce8cfc913fe49a79192c1a47c710200c.
Shared campaign exit 2: MULTIRES FAIL, MESH FAIL, SHAPEKEY REVIEW_REQUIRED. Independent campaign exit 0: POLYPAINT and COMMIT REVIEW_REQUIRED. Both campaigns report unchanged inputs.
## Mask
124416 live samples, zero mismatches against each float32 inversion; 216 changed after double inversion; max residual 2.9802322387695312e-08, RMS 7.744096645178152e-10. Exact dyadic control and inversion Undo/Redo matched. Retained payload 497664 bytes; hidden logical storage 16896 bytes; retained hash correspondence not established. Strict original oracle remains FAIL.
## Mesh normals
24578 vertices. Coordinates restored bitwise; detached normal checkpoint parity exact. Raw versus detached max vector delta BEFORE 0.002475941523864274, AFTER and REDO 0.37178967965162, UNDO zero. View layer update did not change raw normals. Evaluated coordinates differ AFTER/REDO, match BEFORE/UNDO. Actual PBVH/render normal correctness not established.
## Decision
User requests continuing tests before resolving normals. Preserve both failures and all raw evidence. Continue independent BASE repeatability and stress screening; do not silently skip failed workloads or promote diagnostic results. Shared-session compatibility, persistent mask correctness, normals synchronization and candidate ON/OFF qualification remain open. No production changes, no merge. The 225-run matrix is not release-qualified.
