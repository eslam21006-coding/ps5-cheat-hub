#!/bin/sh
# Publishes the version in Makefile. Run tools/package.sh first and commit the sources. Needs git, gh and python.
set -eu
cd "$(dirname "$0")/.."
V=$(sed -n 's/^VERSION := //p' Makefile)
R=$(gh repo view --json nameWithOwner -q .nameWithOwner)
python -I tools/catalog.py "$R" "$(date +%F)" > payloads.json
git push origin HEAD
gh release create "v$V" dist/cheathub.elf "dist/PS5-CheatHub-$V.zip" --title "Cheat Hub $V" --notes "See docs/STATUS.md for the changes."
# The catalog goes last, so Payload Manager never sees a version that cannot be downloaded yet.
git add payloads.json
git commit -m "Offer $V in Payload Manager" "$@"
git push origin HEAD
