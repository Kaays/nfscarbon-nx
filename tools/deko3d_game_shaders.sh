#!/usr/bin/env bash
# The deko3d renderer's game shaders, made on the PC from the game's own shader containers (docs/deko3d-port.md).
#
#   REGION=usa bash tools/deko3d_game_shaders.sh                     every shader in the game's files
#   REGION=usa bash tools/deko3d_game_shaders.sh <shader_capture>    those, and the ones the console captured
#   FIND_ONLY=1 REGION=usa bash tools/deko3d_game_shaders.sh         only looks for them, changes nothing else
#
# The shader containers ({vs,ps}_<xxh3>.bin) come out of assets/game_root_<region> and assets/guest_image_<region>.bin
# (tools/codegen.sh writes it) with tools/find_shaders.cpp, into out/shader_containers_<region>/. A shader the last run
# had and the files do not is said, and the run stops before it replaces anything: give the folder the console captured
# (sdmc:/switch/nfscarbon-nx/shader_capture/) then, and its shaders are taken as well. Without the game's files, a folder
# of captures alone works too. The chain, as nfsmw-nx's:
#   1. XenosRecomp (app/thirdparty/reblue-XenosRecomp, Renut's form) translates each container: the shader table
#      (shader_cache.cpp) and one SPIR-V per shader;
#   2. tools/deko3d_shaders.py: SPIRV-Cross to GLSL, tools/deko3d_glsl.py for uam, and uam as a check that each one
#      compiles; tools/deko3d_glsl_opt.py: the GLSL passes for uam;
#   3. tools/deko3d_shader_package.py: deko3d_glsl.bin (each shader's GLSL compressed alone with a shared dictionary);
#   4. tools/deko3d_shader_table.py: the table without the SPIR-V, built into the NRO by app/cmake/deko3d_engine.cmake.
# Output in out/deko3d_game_shaders/: sd/deko3d_glsl.bin (copy it beside the NRO, sdmc:/switch/nfscarbon-nx/) and
# shader_cache_switch.cpp (the next build takes it). Both are made from the game's data: never commit or
# distribute them.
#
# Needs: tools/deko3d_tools.sh run once (DXC, SPIRV-Cross, uam), Clang (XenosRecomp's code needs it), zstd and Python 3.
set -euo pipefail

if [ $# -gt 1 ] || { [ $# -eq 1 ] && [ ! -d "$1" ]; }; then
  sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'
  exit 1
fi
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REGION="${REGION:-usa}"
CAPTURED="${1:+$(cd "$1" && pwd)}"
GAME="$ROOT/assets/game_root_$REGION"
IMAGE="$ROOT/assets/guest_image_$REGION.bin"
IN="$ROOT/out/shader_containers_$REGION"
TOOLS="$ROOT/out/deko3d_tools"
OUT="$ROOT/out/deko3d_game_shaders"
DXC_BIN="$TOOLS/dxc-bin"

rm -rf "$IN"
if [ -d "$GAME" ]; then
  echo "== looking for the shaders in assets/game_root_$REGION"
  [ -f "$IMAGE" ] || echo "note: no assets/guest_image_$REGION.bin (REGION=$REGION bash tools/codegen.sh writes it): the ones inside default.xex are left out"
  mkdir -p "$ROOT/out"
  "${CXX_HOST:-c++}" -O2 -std=c++20 -o "$ROOT/out/find_shaders" "$ROOT/tools/find_shaders.cpp"
  KNOWN=()
  [ -d "$OUT/glsl_opt" ] && KNOWN=(--known "$OUT/glsl_opt")
  INPUTS=("$GAME")
  [ -f "$IMAGE" ] && INPUTS+=("$IMAGE")
  found=0
  "$ROOT/out/find_shaders" "$IN" "${KNOWN[@]}" "${INPUTS[@]}" || found=$?
  [ -z "${FIND_ONLY:-}" ] || exit 0
  if [ "$found" -eq 1 ]; then
    exit 1
  elif [ "$found" -ne 0 ] && [ -z "$CAPTURED" ]; then
    echo "Not every shader known so far is in the files: run this again with the folder of the console's captures." >&2
    exit 1
  fi
elif [ -z "$CAPTURED" ] || [ -n "${FIND_ONLY:-}" ]; then
  echo "No assets/game_root_$REGION (README, step 2; REGION picks the edition)" >&2
  exit 1
fi
mkdir -p "$IN"
[ -z "$CAPTURED" ] || cp "$CAPTURED"/[vp]s_*.bin "$IN/"

for f in "$DXC_BIN/lib/x64/libdxcompiler.so" "$TOOLS/spirv-cross-build/spirv-cross" "$TOOLS/uam-build/uam"; do
  [ -e "$f" ] || { echo "No $f: run tools/deko3d_tools.sh first" >&2; exit 1; }
done
command -v clang++ >/dev/null || { echo "clang++ not found: XenosRecomp needs Clang" >&2; exit 1; }
command -v zstd >/dev/null || { echo "zstd not found (the package's compressor)" >&2; exit 1; }
[ -d "$ROOT/sdk/thirdparty/fmt/include" ] || { echo "No sdk/thirdparty/fmt: run tools/fetch_thirdparty.py" >&2; exit 1; }

echo "== XenosRecomp"
XR_BUILD="$TOOLS/xenos-recomp-build"
GEN=()
command -v ninja >/dev/null && GEN=(-G Ninja)
CC=clang CXX=clang++ cmake -S "$ROOT/tools/xenos_recomp" -B "$XR_BUILD" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release \
  -DNFSCARBON_FMT_DIR="$ROOT/sdk/thirdparty/fmt" -DNFSCARBON_DXC_BIN="$DXC_BIN" >/dev/null
cmake --build "$XR_BUILD" --target XenosRecomp -j"$(nproc)"
XR="$XR_BUILD/XenosRecomp/XenosRecomp"

echo "== translating $(find "$IN" -name '*.bin' | wc -l) containers from $IN"
rm -rf "$OUT"
mkdir -p "$OUT/spirv"
LD_LIBRARY_PATH="$DXC_BIN/lib/x64" BANJO_DEKO3D_SPIRV_DIR="$OUT/spirv" \
  "$XR" "$IN" "$OUT/shader_cache.cpp" "$ROOT/app/thirdparty/reblue-XenosRecomp/XenosRecomp/shader_common.h" \
  > "$OUT/xenos_recomp.log" 2>&1 || { tail -20 "$OUT/xenos_recomp.log"; exit 1; }
grep -A20 "Recompile failures" "$OUT/xenos_recomp.log" || echo "XenosRecomp: no failures"

echo "== GLSL for uam"
python3 "$ROOT/tools/deko3d_shaders.py" --spirv "$OUT/spirv" --out "$OUT/dk"
python3 "$ROOT/tools/deko3d_glsl_opt.py" --in "$OUT/dk/glsl" --out "$OUT/glsl_opt" | tail -1

echo "== package and table"
python3 "$ROOT/tools/deko3d_shader_package.py" --glsl "$OUT/glsl_opt" --out "$OUT/sd"
rm -f "$OUT/sd/deko3d_glsl_switch.cpp"  # the package goes beside the NRO, not into it
python3 "$ROOT/tools/deko3d_shader_table.py" "$OUT/shader_cache.cpp" "$OUT/shader_cache_switch.cpp"

echo
echo "Done. Copy $OUT/sd/deko3d_glsl.bin to sdmc:/switch/nfscarbon-nx/ and run tools/build.sh (the table is built in)."
echo "Game data: never commit or distribute what is in $OUT."
