#!/usr/bin/env bash
# Runs before every build: the games list from docs/COMPATIBILITY.md, and the Game Packer's page from tools/packer/web.
set -euo pipefail
cd "$(dirname "$0")/.."
python3 scripts/games.py
rm -rf public/notes && mkdir public/notes
grep -ohE 'docs/images/[A-Za-z0-9._-]+' ../docs/RELEASE-NOTES-*.md | sort -u | while read -r f; do cp "../$f" public/notes/; done
rm -rf public/packer-app && mkdir public/packer-app
cd ../tools/packer/web
cp *.html *.js *.css *.svg *.ttf *.wasm *.json LICENSES.txt ../../../website/public/packer-app/
