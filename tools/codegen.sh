#!/bin/bash
# Translates Carbon's default.xex to C++ (app/generated/default) and makes the calls between
# unhooked game functions direct, which LTO needs to inline across files.
#
#   tools/codegen.sh            (REXGLUE defaults to sdk/out/linux-amd64/rexglue)
#   REGION=pal tools/codegen.sh (edition; default usa)
#
# Needs the game extracted to assets/game_root_<region> (tools/fase1_extraer.py) and the code generator built
# from sdk/ for your PC (README.md, step 4). Set PYTHON if Python is not "python3".
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP=$ROOT/app
REXGLUE=${REXGLUE:-$ROOT/sdk/out/linux-amd64/rexglue}
[ -x "$REXGLUE" ] || { echo "rexglue not found at $REXGLUE: run tools/build_rexglue_wsl.sh first"; exit 1; }
PY=${PYTHON:-python3}
REGION=${REGION:-usa}
GAME=assets/game_root_$REGION
[ -f "$ROOT/$GAME/default.xex" ] || { echo "$GAME/default.xex not found: extract the game first"; exit 1; }
MANIFEST=nfscarbon_manifest.toml
[ -f "$APP/nfscarbon_manifest_$REGION.toml" ] && MANIFEST=nfscarbon_manifest_$REGION.toml
cd "$APP"
# Start from an empty folder. The code generator skips files whose inputs did not change, and
# direct_calls.py only rewrites calls that are not direct yet: with the old files kept, a function hooked
# since the last run would stay called as __imp__sub_X and its hook would be silently bypassed.
rm -rf generated/default generated/REGION
# The manifest reads assets/game_root: make it a link to this edition's folder.
if [ -e "$ROOT/assets/game_root" ] && [ ! -L "$ROOT/assets/game_root" ]; then
  echo "assets/game_root is a real folder: rename it to game_root_usa (or the edition it holds)"; exit 1
fi
ln -sfn "game_root_$REGION" "$ROOT/assets/game_root"
echo "== codegen ($REGION: $GAME, $MANIFEST)"
REXGLUE_DUMP_IMAGE="$ROOT/assets/guest_image_$REGION.bin" "$REXGLUE" codegen "$MANIFEST" > codegen.log 2>&1 || { echo "codegen failed, see app/codegen.log"; exit 1; }
if [ "$REGION" != usa ]; then
  # The USA hooks, translated to this edition's addresses (app/src_<region>/).
  if [ -f "$ROOT/assets/guest_image_usa.bin" ]; then
    echo "== hook addresses (usa -> $REGION)"
    "$PY" "$ROOT/tools/map_edition.py" --region "$REGION"
    "$PY" "$ROOT/tools/region_sources.py" --region "$REGION"
  else
    echo "== no assets/guest_image_usa.bin (run tools/codegen.sh for usa once): $REGION builds without hooks"
    rm -rf "$APP/src_$REGION"
  fi
fi
OVERRIDES=overrides.toml
[ "$REGION" = usa ] || OVERRIDES=overrides_$REGION.toml
if grep -q '^scratch_as_local *= *true' "$OVERRIDES" && ! grep -rqE '^\s*PPCRegister r11\{\};' generated/default --include='*.cpp'; then
  # A code generator built before this option ignores it without a word.
  echo "$REXGLUE does not know scratch_as_local: run tools/build_rexglue_wsl.sh, then this again"
  exit 1
fi
if grep -q '^non_volatile_as_local *= *true' "$OVERRIDES"; then
  # A piece of a function that reads a register its function set gets 0 without share_registers: the game crashes or
  # misbehaves. Stop here instead of after a build.
  echo "== registers read before they are written"
  "$PY" "$ROOT/tools/read_before_write.py" generated/default --toml > "$APP/codegen_registers.txt" 2> "$APP/codegen_registers.log"
  if grep -q '^scratch_as_local *= *true' "$OVERRIDES"; then
    # Without the save/restore helpers (__restfpr_14 becomes "0xstfpr_14"): the generator leaves out every call to them.
    "$PY" "$ROOT/tools/read_before_write.py" generated/default --volatile --toml 2>> "$APP/codegen_registers.log" |
      { grep -vE '^"0x(st|ve)' || true; } >> "$APP/codegen_registers.txt"
  fi
  if [ -s "$APP/codegen_registers.txt" ]; then
    echo "$(wc -l < "$APP/codegen_registers.txt") functions need share_registers and do not have it: see app/codegen_registers.txt"
    echo "python3 tools/carry_speedups.py --registers $REGION marks them; then run this again"
    exit 3
  fi
  echo "none"
fi
# The functions some hook replaces: they and the calls to them keep the calling convention of the generator.
# tools/build.sh compares the list with the sources, so that a hook added later is not passed over in silence.
REGION=$REGION "$PY" "$ROOT/tools/direct_calls.py" --list-hooked generated/hooked_functions.txt
# Arguments and the return value of direct calls in host registers instead of PPCContext (tools/args_in_registers/, from
# nfsmw-nx), for the editions whose functions keep their registers as locals (tools/carry_speedups.py).
# ARGS_IN_REGISTERS=off leaves it out.
if grep -q '^non_volatile_as_local *= *true' "$OVERRIDES" && [ "${ARGS_IN_REGISTERS:-on}" != off ]; then
  echo "== arguments in registers"
  CXX_HOST=
  for c in clang++ g++ c++; do command -v "$c" >/dev/null && { CXX_HOST=$c; break; }; done
  [ -n "$CXX_HOST" ] || { echo "no C++ compiler for the PC found (clang++ or g++)"; exit 1; }
  mkdir -p "$ROOT/out"
  "$CXX_HOST" -std=c++20 -O2 -DFMT_HEADER_ONLY -I"$ROOT/sdk/thirdparty/fmt/include" \
    "$ROOT"/tools/args_in_registers/*.cpp -o "$ROOT/out/args_in_registers"
  "$ROOT/out/args_in_registers" generated/default generated/hooked_functions.txt
fi
echo "== direct calls"
REGION=$REGION "$PY" "$ROOT/tools/direct_calls.py"
# The last two write into the finished code, on the lines there are, and leave the functions' flow (PGO) as it is.
# Prefetches in a few loops that wait for memory.
echo "== prefetch hints"
"$PY" "$ROOT/tools/prefetch_hints.py" "$APP/generated/default"
# Single precision multiply-adds as the host's own, where their operands are singles.
echo "== single precision"
"$PY" "$ROOT/tools/single_fma.py" "$APP/generated/default"
echo "$REGION" > generated/REGION
echo "done: app/generated/default ($REGION)"
