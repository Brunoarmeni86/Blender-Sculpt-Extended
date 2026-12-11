"""Verify the immutable historical source copies without network access."""
import hashlib
import json
from pathlib import Path
root = Path(__file__).resolve().parent
manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
for entry in manifest["files"]:
    data = (root / entry["path"]).read_bytes()
    def git_blob(data):
        return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()
    if entry["git_blob_sha1"] not in (git_blob(data), git_blob(data.replace(b"\r\n", b"\n"))):
        raise SystemExit("Historical source changed: " + entry["path"])
print("STABLE01_SMOOTH_HISTORICAL_BLOBS_OK")
