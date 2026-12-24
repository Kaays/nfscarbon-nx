#!/bin/bash
# Builds app/out/switch-<region>/nfscarbon.nro (Linux / macOS / MSYS2).
#
#   tools/build.sh [jobs]        (parallel jobs, 4 by default)
#   REGION=pal tools/build.sh    (edition; default usa. Builds in app/out/switch-<region>, PGO profile in pgo_<region>/)
#   PGO=generate|use|off tools/build.sh    (not given: what the build folder already has)
#
# Needs devkitPro (DEVKITPRO, default /opt/devkitpro; switch-curl for the updater), CMake 3.25+, Ninja, the generated code (tools/codegen.sh) and the
# shader tools (tools/deko3d_tools.sh, once).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
if [ $# -gt 0 ] && ! [[ $1 =~ ^[0-9]+$ ]]; then
  echo "note: $1 is not needed any more (the Mesa driver is gone): tools/build.sh [jobs]"
  shift
fi
JOBS=${1:-4}
if [ ! -x "$ROOT/out/deko3d_tools/uam-build/uam" ]; then
  echo "no shader tools in out/deko3d_tools: run bash tools/deko3d_tools.sh first" >&2
  exit 1
fi
REGION=${REGION:-usa}
OUT=$ROOT/app/out/switch-$REGION
GEN_REGION=$(cat "$ROOT/app/generated/REGION" 2>/dev/null || echo "?")
if [ "$GEN_REGION" != "$REGION" ]; then
  echo "app/generated is for '$GEN_REGION', not '$REGION': run REGION=$REGION bash tools/codegen.sh first" >&2
  exit 1
fi
# Another edition builds translated copies of the hook sources (app/src_<region>/): they follow a change of the sources.
if [ "$REGION" != usa ] && [ -f "$ROOT/app/generated/map_usa_to_$REGION.txt" ]; then
  "${PYTHON:-python3}" "$ROOT/tools/region_sources.py" --region "$REGION" --refresh
fi
# A hook on a function that had none at the last codegen would never be called: its callers go straight to the function.
if [ -f "$ROOT/app/generated/hooked_functions.txt" ]; then
  HOOKED=$(mktemp)
  REGION=$REGION "${PYTHON:-python3}" "$ROOT/tools/direct_calls.py" --list-hooked "$HOOKED" >/dev/null
  if [ -n "$(comm -13 <(sort "$ROOT/app/generated/hooked_functions.txt") <(sort "$HOOKED"))" ]; then
    echo "new hooks since the last codegen: run REGION=$REGION bash tools/codegen.sh first" >&2
    rm -f "$HOOKED"
    exit 1
  fi
  rm -f "$HOOKED"
fi
# A build folder configured from another place (the repository was moved, e.g. to another disk): CMake
# refuses it, so it is configured again here (the objects are rebuilt).
if [ -f "$OUT/CMakeCache.txt" ]; then
  CACHED_SRC=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$OUT/CMakeCache.txt")
  if [ -n "$CACHED_SRC" ] && [ "$CACHED_SRC" != "$ROOT/app" ]; then
    echo "$OUT was configured from $CACHED_SRC: configuring again for $ROOT/app"
    rm -rf "$OUT/CMakeCache.txt" "$OUT/CMakeFiles"
  fi
fi
if [ ! -f "$OUT/CMakeCache.txt" ]; then
  cmake -S "$ROOT/app" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/switch/cmake/switch-devkitA64.cmake" \
    -DREXSDK_DIR="$ROOT/sdk" -DNFSCARBON_REGION="$REGION"
fi
# PGO=generate | use | off (empty keeps what the build folder already has). See app/CMakeLists.txt.
if [ -n "${PGO:-}" ]; then
  [ "$PGO" = off ] && PGO=""
  if [ "$PGO" = use ] && ! ls "$ROOT"/pgo_$REGION/*.gcda >/dev/null 2>&1; then
    echo "PGO=use: no .gcda files in $ROOT/pgo_$REGION (copy them from sdmc:/switch/nfscarbon-nx/pgo)" >&2
    exit 1
  fi
  cmake -S "$ROOT/app" -B "$OUT" -DNFSCARBON_PGO="$PGO" >/dev/null
fi
if [ ! -f "${DEVKITPRO:-/opt/devkitpro}/portlibs/switch/lib/libcurl.a" ]; then
  echo "note: no switch-curl: this NRO will not look for new versions (sudo dkp-pacman -S switch-curl)"
fi
start=$(date +%s)
cmake --build "$OUT" -j "$JOBS"
echo "built $OUT/nfscarbon.nro in $(( ($(date +%s) - start) / 60 )) min"
