#!/usr/bin/env bash
# The PC tools the deko3d renderer's shader chain needs (docs/deko3d-port.md), built once into out/deko3d_tools:
#   DXC         renderbag/dxc-bin, the prebuilt copy nfsmw-nx and XenosRecomp use (Linux binary dxc-linux)
#   SPIRV-Cross KhronosGroup/SPIRV-Cross (Apache-2.0), built here
#   uam         app/thirdparty/uam (fincs, zlib), the PC tool built here
# The chain (tools/deko3d_host_shader.py): HLSL -> DXC -> SPIR-V -> SPIRV-Cross -> GLSL -> uam -> deko3d (DKSH).
# Nothing of this goes into the repository.
#   bash tools/deko3d_tools.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/out/deko3d_tools"
# The versions tested with this port (2026-12-21).
DXC_BIN_COMMIT=12395e36295f950361ca842d8cc461492412facc
SPIRV_CROSS_COMMIT=41c2648c7d1d45b9c97922af2f6ad75e26802c29

fetch() {  # fetch <url> <dir> <commit>
  if [ ! -d "$2/.git" ]; then
    git init -q "$2"
    git -C "$2" remote add origin "$1"
  fi
  git -C "$2" fetch -q --depth 1 origin "$3"
  git -C "$2" checkout -q FETCH_HEAD
}

mkdir -p "$OUT"
fetch https://github.com/renderbag/dxc-bin.git "$OUT/dxc-bin" "$DXC_BIN_COMMIT"
fetch https://github.com/KhronosGroup/SPIRV-Cross.git "$OUT/SPIRV-Cross" "$SPIRV_CROSS_COMMIT"

GEN=()
command -v ninja >/dev/null && GEN=(-G Ninja)
cmake -S "$OUT/SPIRV-Cross" -B "$OUT/spirv-cross-build" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release \
  -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_SHARED=OFF -DSPIRV_CROSS_ENABLE_C_API=OFF >/dev/null
cmake --build "$OUT/spirv-cross-build" --target spirv-cross -j"$(nproc)"
cmake -S "$ROOT/app/thirdparty/uam" -B "$OUT/uam-build" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$OUT/uam-build" --target uam_tool -j"$(nproc)"

DXC="$OUT/dxc-bin/bin/x64/dxc-linux"
chmod +x "$DXC"
echo "DXC:         $(LD_LIBRARY_PATH="$OUT/dxc-bin/lib/x64" "$DXC" --version)"
echo "SPIRV-Cross: $OUT/spirv-cross-build/spirv-cross"
echo "uam:         $("$OUT/uam-build/uam" --version)"
echo "deko3d tools ready in $OUT"
