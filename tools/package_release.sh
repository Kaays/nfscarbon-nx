#!/bin/bash
# Zips each edition's NRO with the shipped nfscarbon.toml for a GitHub release:
# out/regions/nfscarbon-nx-<region>.zip from out/regions/<region>/nfscarbon.nro (tools/all_regions.sh).
#
# With a shader pack (out/nfscarbon-shaders.zip, from tools/make_shader_pack.py; never committed), its shaders/
# folder goes into every zip, for players who install by hand, and the pack itself is copied to out/regions/ to
# be uploaded with the release: the installer page takes it from there.
#
#   tools/package_release.sh                  (every edition that has an NRO there)
#   REGIONS="usa fr" tools/package_release.sh
#   SHADER_PACK=path/to/nfscarbon-shaders.zip tools/package_release.sh
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=$ROOT/out/regions
REGIONS=${REGIONS:-"usa pal2 pal fr it de es collector_usa collector_pal"}
SHADER_PACK=${SHADER_PACK:-$ROOT/out/nfscarbon-shaders.zip}
if [ -f "$SHADER_PACK" ]; then
  echo "shader pack: $SHADER_PACK"
  cp "$SHADER_PACK" "$DEST/nfscarbon-shaders.zip"
else
  echo "no shader pack ($SHADER_PACK): zips without shaders/"
  SHADER_PACK=
fi
for r in $REGIONS; do
  nro=$DEST/$r/nfscarbon.nro
  if [ ! -f "$nro" ]; then
    echo "$r: no $nro, skipped"
    continue
  fi
  d=$(mktemp -d)
  cp "$nro" "$ROOT/app/nfscarbon.toml" "$d"/
  extra=
  if [ -n "$SHADER_PACK" ]; then
    unzip -q "$SHADER_PACK" 'shaders/*' -d "$d"
    extra=shaders
  fi
  (cd "$d" && zip -q -r "nfscarbon-nx-$r.zip" nfscarbon.nro nfscarbon.toml $extra)
  mv "$d/nfscarbon-nx-$r.zip" "$DEST/"
  rm -rf "$d"
  echo "$r: out/regions/nfscarbon-nx-$r.zip"
done
[ -n "$SHADER_PACK" ] && echo "upload out/regions/nfscarbon-shaders.zip with the release too (the installer page uses it)"
exit 0
