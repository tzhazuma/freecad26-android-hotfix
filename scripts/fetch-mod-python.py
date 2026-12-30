#!/usr/bin/env python3
import json, os, subprocess, sys, time, urllib.request
from concurrent.futures import ThreadPoolExecutor
TAG = "26.3"
OUT_ROOT = sys.argv[1] if len(sys.argv) > 1 else "/tmp/fc-modpy"
os.makedirs(OUT_ROOT, exist_ok=True)
def fetch_rel(rel):
    dst = os.path.join(OUT_ROOT, rel)
    if os.path.exists(dst) and os.path.getsize(dst) > 0: return rel, True
    url = f"https://raw.githubusercontent.com/FreeCAD/FreeCAD/{TAG}/{rel}"
    for attempt in range(4):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "curl/8"})
            with urllib.request.urlopen(req, timeout=40) as r: data = r.read()
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f: f.write(data)
            return rel, True
        except Exception: time.sleep(1.5 * (attempt + 1))
    return rel, False
tree = json.loads(subprocess.check_output(["gh", "api", f"repos/FreeCAD/FreeCAD/git/trees/{TAG}?recursive=1"], text=True))["tree"]
targets = [e["path"] for e in tree if e["path"].startswith("src/Mod/") and e.get("type") == "blob" and (e["path"].endswith(".py") or e["path"].endswith(".ui") or e["path"].endswith(".qrc"))]
with ThreadPoolExecutor(max_workers=24) as ex:
    res = list(ex.map(fetch_rel, targets))
fails = [r for r, ok in res if not ok]
print(f"fetched {len(targets)} files, fails={len(fails)}", flush=True)
if fails: sys.exit(1)
