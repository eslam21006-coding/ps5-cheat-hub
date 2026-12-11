#!/bin/sh
# Builds the console program and packs dist/PS5-CheatHub-<version>.zip. Needs PS5_PAYLOAD_SDK, make, python3.
set -eu
cd "$(dirname "$0")/.."
V=$(sed -n 's/^VERSION := //p' Makefile)
make
python3 -I - "$V" <<'P'
import hashlib, os, sys, zipfile
v = sys.argv[1]
os.makedirs("dist", exist_ok=True)
files = {"cheathub.elf": "build/cheathub.elf", "README.md": "README.md", "LICENSE": "LICENSE"}
for d in ("docs", "src", "web", "assets", "tests", "tools", "third_party"):
    for base, _, names in os.walk(d):
        for n in names:
            if "__pycache__" in base: continue
            p = os.path.join(base, n).replace(os.sep, "/")
            files[p if d == "docs" else "source/" + p] = p
files["source/Makefile"] = "Makefile"
files["source/LICENSE"] = "LICENSE"
sums = "".join(f"{hashlib.sha256(open(p, 'rb').read()).hexdigest()}  {n}\n" for n, p in sorted(files.items()))
out = f"dist/PS5-CheatHub-{v}.zip"
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for n, data in [(n, open(p, "rb").read()) for n, p in sorted(files.items())] + [("SHA256SUMS", sums.encode())]:
        i = zipfile.ZipInfo(n, (2026, 1, 1, 0, 0, 0))  # fixed date: the same input gives the same archive
        i.compress_type = zipfile.ZIP_DEFLATED
        i.external_attr = 0o644 << 16
        z.writestr(i, data)
print(out, hashlib.sha256(open(out, "rb").read()).hexdigest())
P
cp build/cheathub.elf dist/cheathub.elf
