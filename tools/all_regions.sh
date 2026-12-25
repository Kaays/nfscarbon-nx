#!/bin/bash
# Code generation and build for every edition whose game is extracted, one after the other, with a
# short report of what each edition got (hooks mapped, hook sources left out, PGO, build result).
#
#   tools/all_regions.sh [jobs]
#   REGIONS="usa fr" tools/all_regions.sh ...   (only these editions)
#
# Order: usa first (the other editions find the USA hook addresses in its image), collector_pal last
# (app/generated is left with the last edition). An edition without assets/game_root_<region>/default.xex
# is skipped. PGO: an edition with a profile of its own in pgo_<region>/ is built with it; the others with one made from
# pgo_collector_usa/ (tools/carry_profile.py; PROFILE_FROM=<region> names another source), or without if there is none.
#
# Writes out/regions/report.txt, out/regions/<region>.log (codegen and build output) and
# out/regions/<region>/nfscarbon.nro.
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
JOBS=${1:-4}
PROFILE_FROM=${PROFILE_FROM:-collector_usa}
REGIONS=${REGIONS:-"usa pal2 pal fr it de es collector_usa collector_pal"}
DEST=$ROOT/out/regions
mkdir -p "$DEST"
REPORT=$DEST/report.txt
echo "nfscarbon-nx editions, $(date '+%Y-%m-%d %H:%M'), commit $(git -C "$ROOT" rev-parse --short HEAD)" > "$REPORT"

for r in $REGIONS; do
  log=$DEST/$r.log
  if [ ! -f "$ROOT/assets/game_root_$r/default.xex" ]; then
    echo "$r: skipped (no assets/game_root_$r/default.xex)" | tee -a "$REPORT"
    continue
  fi
  echo "== $r: codegen"
  # Exit code 3: functions that need share_registers and were not marked yet. They are, and it runs again.
  for try in 1 2 3; do
    REGION=$r bash "$ROOT/tools/codegen.sh" > "$log" 2>&1
    code=$?
    [ $code -eq 3 ] || break
    "${PYTHON:-python3}" "$ROOT/tools/carry_speedups.py" --registers "$r" | tee -a "$REPORT"
  done
  if [ $code -ne 0 ]; then
    echo "$r: CODEGEN FAILED (see out/regions/$r.log)" | tee -a "$REPORT"
    continue
  fi
  pgo=off
  profile=""
  if ls "$ROOT"/pgo_$r/*.gcda >/dev/null 2>&1 && [ ! -f "$ROOT/pgo_$r/CARRIED" ]; then
    pgo=use
    profile=" (its own profile)"
  elif [ "$r" != "$PROFILE_FROM" ] && ls "$ROOT"/pgo_$PROFILE_FROM/*.gcda >/dev/null 2>&1; then
    if "${PYTHON:-python3}" "$ROOT/tools/carry_profile.py" "$r" --from "$PROFILE_FROM" >> "$log" 2>&1; then
      pgo=use
      profile=" (made from $PROFILE_FROM's)"
    else
      profile=" (tools/carry_profile.py failed, see out/regions/$r.log)"
    fi
  fi
  echo "== $r: build (PGO $pgo$profile)"
  if REGION=$r PGO=$pgo bash "$ROOT/tools/build.sh" "$JOBS" >> "$log" 2>&1; then
    mkdir -p "$DEST/$r"
    cp "$ROOT/app/out/switch-$r/nfscarbon.nro" "$DEST/$r/nfscarbon.nro"
    result="built"
  else
    result="BUILD FAILED (see out/regions/$r.log)"
  fi
  {
    echo "$r: $result, PGO $pgo$profile"
    # map_edition.py and region_sources.py lines (none for usa, whose hooks need no mapping).
    grep -E "^mapped |hook sources translated|^  left out |functions paired with|: counts of " "$log" | sed 's/^/    /'
  } | tee -a "$REPORT"
done
echo "report: $REPORT"
