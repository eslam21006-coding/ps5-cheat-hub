"""Prints the payloads.json that Payload Manager reads. Usage: catalog.py owner/repo YYYY-MM-DD"""
import hashlib, json, re, sys

repo, day = sys.argv[1:]
version = re.search(r"^VERSION := (\S+)", open("Makefile").read(), re.M)[1]
elf = open("dist/cheathub.elf", "rb").read()
assert f"Cheat Hub {version} is ready".encode() in elf, "dist/cheathub.elf is not version " + version
print(json.dumps({"name": "Cheat Hub", "payloads": [{
    "id": "cheathub", "name": "Cheat Hub", "filename": "cheathub.elf", "version": "v" + version, "last_update": day,
    "url": f"https://github.com/{repo}/releases/download/v{version}/cheathub.elf", "checksum": hashlib.sha256(elf).hexdigest(),
    "description": "Cheat manager for offline single-player games", "category": "Games", "source": f"https://github.com/{repo}"}]}, indent=2))
