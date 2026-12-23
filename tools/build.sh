#!/bin/bash
# Builds app/out/switch-<region>/nfscarbon.nro (Linux / macOS / MSYS2).
#
#   tools/build.sh /path/to/mesa-sdk/opt/devkitpro/portlibs/switch [jobs]
#   REGION=pal tools/build.sh ...   (edition; default usa. Builds in app/out/switch-<region>,
#                                     PGO profile in pgo_<region>/)
#
# Needs devkitPro (DEVKITPRO, default /opt/devkitpro), CMake 3.25+, Ninja, the generated code
# (tools/codegen.sh) and the NVK SDK built with mesa/mesa-switch-nfsmw.patch (mesa/README.md).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MESA=${1:?usage: tools/build.sh <mesa sdk>/opt/devkitpro/portlibs/switch [jobs]}
# Absolute, so the path CMake keeps does not depend on the folder the build was started from.
MESA=$(cd "$MESA" && pwd)
JOBS=${2:-4}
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
    -DREXSDK_DIR="$ROOT/sdk" -DREXGLUE_SWITCH_NVK_SDK="$MESA" -DNFSCARBON_REGION="$REGION"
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
# DEKO3D=on | off (empty keeps what the build folder already has): the deko3d renderer's parts, work in progress
# (docs/deko3d-port.md, deko3d branch). Off by default.
if [ -n "${DEKO3D:-}" ]; then
  if [ "$DEKO3D" = on ]; then DEKO3D_FLAG=ON; else DEKO3D_FLAG=OFF; fi
  cmake -S "$ROOT/app" -B "$OUT" -DNFSCARBON_DEKO3D="$DEKO3D_FLAG" >/dev/null
fi
start=$(date +%s)
cmake --build "$OUT" -j "$JOBS"
echo "built $OUT/nfscarbon.nro in $(( ($(date +%s) - start) / 60 )) min"
