#!/usr/bin/env bash
# Puts the installer page together in a folder of its own, as .github/workflows/installer-pages.yml publishes it:
#
#   bash installer/tools/assemble.sh <empty folder>
#
# The page's files, the two Python tools of the shader chain as they are in tools/, the translator's shader_common.h, Pyodide
# (from npm, checked) and installer/release/ (the release zips and manifest.json, when they are there).
# To try it: python3 installer/tools/serve.py <folder>
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PYODIDE=0.27.7
PYODIDE_SHA256=89d5d952675eb08e11286e52c7238f1248ce71726e896db9703e73bef23dc343
[ $# -eq 1 ] || { sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
mkdir -p "$1"
OUT="$(cd "$1" && pwd)"
[ -z "$(ls -A "$OUT")" ] || { echo "$OUT is not empty" >&2; exit 1; }

cd "$ROOT/installer"
cp -r index.html app.js worker.js shader_worker.js sw.js banner.png icon-32.png icon-192.png lib NOTICES.md "$OUT/"
mkdir "$OUT/wasm" "$OUT/py" "$OUT/pyodide"
cp wasm/*.mjs wasm/*.wasm wasm/lsfgprep-bundle.js "$OUT/wasm/"
cp "$ROOT/tools/deko3d_glsl.py" "$ROOT/tools/deko3d_glsl_opt.py" "$OUT/py/"
cp "$ROOT/app/thirdparty/reblue-XenosRecomp/XenosRecomp/shader_common.h" "$OUT/"
[ ! -d release ] || cp -r release "$OUT/"

ARCHIVE="$ROOT/out/pyodide-$PYODIDE.tgz"
if [ ! -f "$ARCHIVE" ]; then
  mkdir -p "$ROOT/out"
  curl -fsSL -o "$ARCHIVE.part" "https://registry.npmjs.org/pyodide/-/pyodide-$PYODIDE.tgz"
  mv "$ARCHIVE.part" "$ARCHIVE"
fi
echo "$PYODIDE_SHA256  $ARCHIVE" | sha256sum -c --quiet
tar xzf "$ARCHIVE" -C "$OUT/pyodide" --strip-components=1 \
  package/pyodide.mjs package/pyodide.asm.js package/pyodide.asm.wasm package/python_stdlib.zip package/pyodide-lock.json
echo "the page is in $OUT ($(du -sh "$OUT" | cut -f1))"
