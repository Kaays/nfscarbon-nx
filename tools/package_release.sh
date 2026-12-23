#!/bin/bash
# Zips each edition's NRO with the shipped nfscarbon.toml for a GitHub release:
# out/regions/nfscarbon-nx-<region>.zip from out/regions/<region>/nfscarbon.nro (tools/all_regions.sh).
#
#   tools/package_release.sh                  (every edition that has an NRO there)
#   REGIONS="usa fr" tools/package_release.sh
#
# The renderer's shaders (deko3d_glsl.bin, tools/deko3d_game_shaders.sh) are made from the game's data, so they are not
# in the zips.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=$ROOT/out/regions
REGIONS=${REGIONS:-"usa pal2 pal fr it de es collector_usa collector_pal"}
for r in $REGIONS; do
  nro=$DEST/$r/nfscarbon.nro
  if [ ! -f "$nro" ]; then
    echo "$r: no $nro, skipped"
    continue
  fi
  rm -f "$DEST/nfscarbon-nx-$r.zip"
  zip -q -j "$DEST/nfscarbon-nx-$r.zip" "$nro" "$ROOT/app/nfscarbon.toml"
  echo "$r: out/regions/nfscarbon-nx-$r.zip"
done
