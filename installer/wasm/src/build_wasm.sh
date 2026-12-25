#!/usr/bin/env bash
# Builds the installer page's three WebAssembly modules (installer/wasm/*.mjs, *.wasm), which are kept in the repository so the
# page can be published without this build:
#
#   bash installer/wasm/src/build_wasm.sh [game_shaders] [spirv_cross] [dxc_web]        (nothing: all three)
#
#   game_shaders  the search for the game's shaders and XenosRecomp, from this repository: after any change to
#                 app/thirdparty/reblue-XenosRecomp or tools/shader_containers.h
#   spirv_cross   the commit of tools/deko3d_tools.sh
#   dxc_web       DirectXShaderCompiler v1.8.2407, the version of tools/deko3d_tools.sh's dxc-bin (over an hour on two cores)
#
# With the same versions as the PC chain's, the page's shaders are the same as those of tools/deko3d_game_shaders.sh, byte for
# byte (installer/test/chain.mjs checks it).
# Needs: Emscripten 3.1.58 (em++ on the PATH; conda-forge's emscripten=3.1.58 was used), CMake, Ninja, a C++ compiler, git, and
# sdk/thirdparty as tools/fetch_thirdparty.py leaves it (fmt, libmspack; or FMT=, MSPACK= name their folders).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="$ROOT/installer/wasm"
WORK="${WORK:-$ROOT/out/wasm}"
FMT="${FMT:-$ROOT/sdk/thirdparty/fmt}"
MSPACK="${MSPACK:-$ROOT/sdk/thirdparty/libmspack/cabextract/mspack}"
XR="$ROOT/app/thirdparty/reblue-XenosRecomp"
DXC_TAG=v1.8.2407
SPIRV_CROSS_COMMIT="$(sed -n 's/^SPIRV_CROSS_COMMIT=//p' "$ROOT/tools/deko3d_tools.sh")"
[ $# -gt 0 ] || set -- game_shaders spirv_cross dxc_web
command -v em++ >/dev/null || { echo "em++ not found: Emscripten 3.1.58" >&2; exit 1; }
mkdir -p "$WORK"

MODULE=(-sEXPORT_ES6=1 -sMODULARIZE=1 -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web,worker,node)

fetch() {  # fetch <url> <dir> <commit or tag>
  if [ ! -d "$2/.git" ]; then
    git init -q "$2"
    git -C "$2" remote add origin "$1"
  fi
  git -C "$2" fetch -q --depth 1 origin "$3"
  git -C "$2" checkout -q FETCH_HEAD
}

game_shaders() {
  emcc -O2 -w -I"$MSPACK" -c "$MSPACK/lzxd.c" -o "$WORK/lzxd.o"
  # RENUT_RECOMP and RENUT_VERTEX_INPUTS_MORPH: as tools/xenos_recomp/CMakeLists.txt
  em++ -std=c++20 -O2 -w -fexceptions -fms-extensions -I"$XR" -I"$XR/XenosRecomp" -I"$ROOT/tools" -I"$FMT/include" \
    -I"$XR/thirdparty/xxHash" -I"$MSPACK" -include "$HERE/translator_pch.h" -include fmt/format.h -DFMT_HEADER_ONLY \
    -DXXH_INLINE_ALL -DRENUT_RECOMP -DRENUT_VERTEX_INPUTS_MORPH "$HERE/game_shaders.cpp" \
    "$XR/XenosRecomp/shader_recompiler.cpp" "$WORK/lzxd.o" -o "$OUT/game_shaders.mjs" -sEXPORT_NAME=createGameShaders \
    "${MODULE[@]}" -sSTACK_SIZE=4MB -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=UTF8ToString,HEAPU8
}

spirv_cross() {
  local s="$WORK/SPIRV-Cross"
  fetch https://github.com/KhronosGroup/SPIRV-Cross.git "$s" "$SPIRV_CROSS_COMMIT"
  em++ -std=c++17 -O2 -w -fexceptions -I"$s" "$s"/{main,spirv_cfg,spirv_cpp,spirv_cross,spirv_cross_parsed_ir}.cpp \
    "$s"/{spirv_cross_util,spirv_glsl,spirv_hlsl,spirv_msl,spirv_parser,spirv_reflect}.cpp -o "$OUT/spirv_cross.mjs" \
    -sEXPORT_NAME=createSpirvCross "${MODULE[@]}" -sSTACK_SIZE=4MB -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 \
    -sEXPORTED_RUNTIME_METHODS=FS,callMain
}

dxc_web() {
  local s="$WORK/DirectXShaderCompiler"
  fetch https://github.com/microsoft/DirectXShaderCompiler.git "$s" "refs/tags/$DXC_TAG"
  git -C "$s" submodule update -q --init --depth 1 external/SPIRV-Headers external/SPIRV-Tools external/DirectX-Headers
  # The host's own code generators first, then the library for the browser (nfsmw-nx's shaders/wasm/link_dxc_wasm.sh)
  local common=(-G Ninja -S "$s" -C "$s/cmake/caches/PredefinedParams.cmake" -DCMAKE_BUILD_TYPE=Release -DSPIRV_BUILD_TESTS=OFF
                -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF)
  cmake "${common[@]}" -B "$WORK/dxc-host" -DCMAKE_C_FLAGS=-w -DCMAKE_CXX_FLAGS=-w >/dev/null
  ninja -C "$WORK/dxc-host" llvm-tblgen clang-tblgen
  local flags=(-w -fexceptions -D_LIBCPP_ENABLE_CXX17_REMOVED_UNARY_BINARY_FUNCTION -D_LIBCPP_ENABLE_CXX17_REMOVED_AUTO_PTR
               -D_LIBCPP_ENABLE_CXX20_REMOVED_TYPE_TRAITS)
  emcmake cmake "${common[@]}" -B "$WORK/dxc-wasm" -DENABLE_SPIRV_CODEGEN=ON -DLLVM_TARGETS_TO_BUILD=None \
    -DLLVM_ENABLE_THREADS=OFF -DLLVM_ENABLE_EH=ON -DLLVM_ENABLE_RTTI=ON -DLLVM_TABLEGEN="$WORK/dxc-host/bin/llvm-tblgen" \
    -DCLANG_TABLEGEN="$WORK/dxc-host/bin/clang-tblgen" "-DCMAKE_C_FLAGS=-w -fexceptions" "-DCMAKE_CXX_FLAGS=${flags[*]}" >/dev/null
  ninja -C "$WORK/dxc-wasm" dxcompiler
  em++ -O2 -std=gnu++17 -DNDEBUG -D_GNU_SOURCE -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS \
    -DENABLE_SPIRV_CODEGEN "${flags[@]}" -fms-extensions -I"$s/include" -I"$WORK/dxc-wasm/include" \
    -I"$s/external/DirectX-Headers/include/directx" -I"$s/external/DirectX-Headers/include/wsl/stubs" "$HERE/dxc_web.cpp" \
    "$WORK"/dxc-wasm/tools/clang/tools/dxcompiler/CMakeFiles/dxcompiler.dir/*.o \
    -Wl,--start-group $(find "$WORK/dxc-wasm" -name '*.a' ! -name libdxcompiler.a) -Wl,--end-group -o "$OUT/dxc_web.mjs" \
    -sEXPORT_NAME=createDxc "${MODULE[@]}" -sINITIAL_MEMORY=128MB -sSTACK_SIZE=8MB -sEXPORTED_FUNCTIONS=_malloc,_free \
    -sEXPORTED_RUNTIME_METHODS=UTF8ToString,HEAPU8
}

for module in "$@"; do
  echo "== $module"
  "$module"
done
ls -l "$OUT"/*.wasm
