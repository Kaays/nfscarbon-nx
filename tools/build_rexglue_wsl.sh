#!/bin/bash
# Builds the code generator (rexglue) for your PC on Linux / WSL: sdk/out/linux-amd64/rexglue.
#
#   tools/build_rexglue_wsl.sh
#
# Needs Clang 20 or newer (the SDK uses C++23's std::expected; Clang 18 with libstdc++ 13 rejects it), CMake 3.25+,
# Ninja and the X11/Wayland development headers the SDK's runtime library is built with (the code generator links it):
#
#   wget https://apt.llvm.org/llvm.sh && sudo bash llvm.sh 20
#   sudo apt install cmake ninja-build pkg-config libx11-dev libx11-xcb-dev libxext-dev libxcursor-dev libxi-dev \
#        libxrandr-dev libxss-dev libxtst-dev libxfixes-dev libxkbcommon-dev libwayland-dev wayland-protocols
#
# Uses the newest Clang it finds (clang++-NN or clang++, 20 or newer); set CLANG / CLANGXX to pick one.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
# Compiler: CLANG / CLANGXX if set, otherwise the newest clang++-NN on the PATH, otherwise plain clang++
# (any of them must be Clang 20 or newer).
if [ -z "${CLANGXX:-}" ]; then
  for v in 30 29 28 27 26 25 24 23 22 21 20; do
    if command -v "clang++-$v" >/dev/null && command -v "clang-$v" >/dev/null; then
      CLANGXX=clang++-$v; CLANG=clang-$v; break
    fi
  done
  if [ -z "${CLANGXX:-}" ] && command -v clang++ >/dev/null; then
    CLANGXX=clang++; CLANG=${CLANG:-clang}
  fi
fi
[ -n "${CLANGXX:-}" ] || { echo "no clang++ found: install Clang 20 or newer (see the top of this script)"; exit 1; }
CLANG=${CLANG:-${CLANGXX/clang++/clang}}
CLANG_MAJOR=$("$CLANGXX" -dumpversion | cut -d. -f1)
if [ "$CLANG_MAJOR" -lt 20 ] 2>/dev/null; then
  echo "$CLANGXX is Clang $CLANG_MAJOR; the SDK needs Clang 20 or newer (see the top of this script)"; exit 1
fi
echo "compiler: $CLANGXX (Clang $CLANG_MAJOR)"
[ -f "$ROOT/sdk/thirdparty/fmt/CMakeLists.txt" ] || { echo "run 'python3 tools/fetch_thirdparty.py' first"; exit 1; }

# -march=x86-64-v2: the SDK's byte swapping uses SSSE3/SSE4.1 (its CMakePresets.json sets the same).
cmake -S "$ROOT/sdk" -B "$ROOT/out/host" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$CLANG" -DCMAKE_CXX_COMPILER="$CLANGXX" \
  -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2 \
  -DREXGLUE_ENABLE_TRACY=OFF
if ! cmake --build "$ROOT/out/host" --target rexglue; then
  # A system update replaces headers with ones that carry older dates than the last build: ninja sees nothing to do, but
  # Clang refuses its precompiled headers ("has been modified since the precompiled header"). Once more without them.
  echo "== build failed: trying once more with new precompiled headers"
  find "$ROOT/out/host" -name '*.pch' -delete
  cmake --build "$ROOT/out/host" --target rexglue
fi
echo
echo "done: $ROOT/sdk/out/linux-amd64/rexglue"
echo "next: REXGLUE=$ROOT/sdk/out/linux-amd64/rexglue tools/codegen.sh"
