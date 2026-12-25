#!/bin/bash
# Zips each edition's NRO with the shipped nfscarbon.toml for a GitHub release:
# out/regions/nfscarbon-nx-<region>.zip from out/regions/<region>/nfscarbon.nro (tools/all_regions.sh).
#
#   tools/package_release.sh                  (every edition that has an NRO there)
#   REGIONS="usa fr" tools/package_release.sh
#
# out/pipeline_seed.bin goes in too (tools/pipeline_seed.py: a pipeline_list.bin of a console that has played a good deal, with
# what it lacks added), so a first start knows which shader variants to compile before the game runs.
#
# The renderer's shaders (deko3d_glsl.bin) are made from the game's data, so they are not in the zips: the installer page makes
# them from the player's disc, and tools/deko3d_game_shaders.sh on the PC.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=$ROOT/out/regions
REGIONS=${REGIONS:-"usa pal2 pal fr it de es collector_usa collector_pal"}
SEED=$ROOT/out/pipeline_seed.bin
[ -f "$SEED" ] || { echo "No out/pipeline_seed.bin (tools/pipeline_seed.py): a first start would compile while playing" >&2; exit 1; }
for r in $REGIONS; do
  nro=$DEST/$r/nfscarbon.nro
  if [ ! -f "$nro" ]; then
    echo "$r: no $nro, skipped"
    continue
  fi
  rm -f "$DEST/nfscarbon-nx-$r.zip"
  zip -q -j "$DEST/nfscarbon-nx-$r.zip" "$nro" "$ROOT/app/nfscarbon.toml" "$SEED"
  echo "$r: out/regions/nfscarbon-nx-$r.zip"
done
