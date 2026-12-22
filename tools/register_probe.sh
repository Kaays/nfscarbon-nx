#!/bin/bash
# Prepares the code generator option non_volatile_as_local (r14-r31, f14-f31, v14-v31, v64-v127 as C++ locals).
#
#   REGION=collector_usa bash tools/register_probe.sh
#
# Generates the game's code with the option on into a folder of its own (out/register_probe), lists the functions that
# read such a register before writing it (they get it from the function that jumps to them and need share_registers),
# and packs both into out/register_probe.tar.xz. app/ is not touched: the next build is the same as before.
# The package holds code generated from your copy of the game: never publish it.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
REGION=${REGION:-usa}
REXGLUE=${REXGLUE:-$ROOT/sdk/out/linux-amd64/rexglue}
PY=${PYTHON:-python3}
[ -x "$REXGLUE" ] || { echo "rexglue not found at $REXGLUE: run tools/build_rexglue_wsl.sh first"; exit 1; }
GAME=$ROOT/assets/game_root_$REGION
[ -f "$GAME/default.xex" ] || { echo "$GAME/default.xex not found"; exit 1; }
MANIFEST=nfscarbon_manifest.toml
[ -f "$ROOT/app/nfscarbon_manifest_$REGION.toml" ] && MANIFEST=nfscarbon_manifest_$REGION.toml

OUT=$ROOT/out/register_probe
rm -rf "$OUT" "$OUT.tar.xz"
mkdir -p "$OUT/app/generated" "$OUT/assets"
cp "$ROOT"/app/*.toml "$OUT/app/"
ln -s "$GAME" "$OUT/assets/game_root"
sed -i 's/^non_volatile_as_local *= *false/non_volatile_as_local = true/' "$OUT"/app/overrides*.toml
OVERRIDES=overrides.toml
[ "$REGION" = usa ] || OVERRIDES=overrides_$REGION.toml
grep -q '^non_volatile_as_local = true' "$OUT/app/$OVERRIDES" || { echo "the option is not in $OVERRIDES"; exit 1; }

echo "== codegen with non_volatile_as_local ($REGION)"
cd "$OUT/app"
"$REXGLUE" codegen "$MANIFEST" > "$OUT/codegen.log" 2>&1 || { tail -5 "$OUT/codegen.log"; echo "codegen failed: $OUT/codegen.log"; exit 1; }
ls generated/default/*_recomp.*.cpp >/dev/null 2>&1 || { echo "no generated code in $OUT/app/generated/default"; exit 1; }

echo "== registers read before they are written (a few minutes)"
"$PY" "$ROOT/tools/read_before_write.py" generated/default --toml > "$OUT/marks.txt" 2> "$OUT/scan.txt"
grep '^TOTAL' "$OUT/scan.txt" || true

echo "== packing"
cd "$OUT"
tar -cf - app/generated app/"$OVERRIDES" marks.txt scan.txt codegen.log | xz -T0 -6 > "$OUT.tar.xz"
rm -rf "$OUT"
echo "done: $OUT.tar.xz ($(du -h "$OUT.tar.xz" | cut -f1))"
