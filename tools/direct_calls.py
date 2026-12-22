#!/usr/bin/env python3
"""Rewrite calls between recompiled game functions so the compiler can inline them.

Every recompiled function sub_X is a weak, noinline alias of __imp__sub_X
(DEFINE_REX_FUNC in generated/default/nfscarbon_pch.h), so a hook defined in
src/ can replace it at link time. The price is that no call to sub_X can be
inlined. For functions nobody hooks, calling __imp__sub_X is the same code and
lets clang inline it (within a file, or across files with ThinLTO).

Hooked functions keep their sub_X calls: any sub_8XXXXXXX named in app/src/,
app/renderer/ or a .toml file of app/ counts as hooked. nfscarbon_init.cpp (the dispatch
table for indirect calls) is never touched, so indirect calls still see hooks.

Run after every codegen (the generated folder is not in git):
From nfs-carbon-recomp/tools/direct_calls.py, with the paths of this tree
(the game lives in app/). tools/codegen.sh runs it for you.

    python tools/direct_calls.py            apply
    python tools/direct_calls.py --undo     restore plain sub_X calls
    python tools/direct_calls.py --status
"""

import argparse
import os
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent / "app"
GEN = ROOT / "generated" / "default"
HOOK_SOURCES = [ROOT / "src", ROOT / "renderer"]

NAME = re.compile(r"\bsub_(8[0-9A-Fa-f]{7})\b")
# Game functions and the PowerPC register save/restore helpers.
FUNC = r"(sub_8[0-9A-Fa-f]{7}|__(?:save|rest)(?:gprlr|fpr|vmx)_\d+)"
DEFINED = re.compile(r"DEFINE_REX_FUNC\(" + FUNC + r"\)")
CALL = re.compile(r"(?<![\w&])" + FUNC + r"\(ctx, base\)")
DIRECT = re.compile(r"__imp__" + FUNC + r"\(ctx, base\)")


def hook_files():
    """The sources built for this edition (REGION, default usa; app/CMakeLists.txt) and its .toml files."""
    region = os.environ.get("REGION", "usa")
    skip = set()
    if region != "usa":
        listing = (ROOT / "hooks_usa.txt").read_text(encoding="utf-8").splitlines()
        skip = {(ROOT / line.strip()).resolve() for line in listing if line.startswith("src/")}
    dirs = HOOK_SOURCES + ([ROOT / f"src_{region}"] if region != "usa" else [])
    files = [p for d in dirs if d.is_dir() for p in d.rglob("*")
             if p.suffix in (".cpp", ".h", ".cc", ".hpp") and p.resolve() not in skip]
    if region == "usa":
        files += [ROOT / "nfscarbon_manifest.toml", ROOT / "overrides.toml"]
    else:
        files += [ROOT / f"nfscarbon_manifest_{region}.toml", ROOT / f"overrides_{region}.toml"]
    files += [ROOT / "nfscarbon.toml"]
    return files


def hooked_addresses():
    """sub_ names in the sources built for this edition."""
    hooked = set()
    for path in hook_files():
        if not path.is_file():
            continue
        hooked.update("sub_" + m.upper() for m in NAME.findall(
            path.read_text(encoding="utf-8", errors="ignore")))
    return hooked


# A hook definition: REX_FUNC(sub_X), or a wrapper macro whose first argument is sub_X.
HOOK_DEF = re.compile(r"^\s*(?:extern\s+\"C\"\s+)?(?:REX_FUNC|NFSCARBON_[A-Z0-9_]+)\(sub_(8[0-9A-Fa-f]{7})\b",
                      re.MULTILINE)


def duplicate_hooks():
    """Addresses hooked by more than one source file. Two definitions of one sub_X do not always fail to
    link (an archive member that is not needed for anything else is simply left out), so one hook can
    silently replace another; this catches it before the build."""
    owners = {}
    for path in hook_files():
        if not path.is_file() or path.suffix == ".toml":
            continue
        for m in set(HOOK_DEF.findall(path.read_text(encoding="utf-8", errors="ignore"))):
            owners.setdefault("sub_" + m.upper(), []).append(path.relative_to(ROOT).as_posix())
    return {name: paths for name, paths in owners.items() if len(paths) > 1}


def Key(name):
    """sub_ addresses compare case-insensitively; helper names as they are."""
    return "sub_" + name[4:].upper() if name.startswith("sub_") else name


def recomp_files():
    return sorted(GEN.glob("nfscarbon_recomp.*.cpp"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--undo", action="store_true")
    parser.add_argument("--status", action="store_true")
    parser.add_argument("--list-hooked", metavar="FILE", help="only write the hooked functions, one a line (tools/args_in_registers)")
    args = parser.parse_args()

    if args.list_hooked:
        hooked = hooked_addresses()
        pathlib.Path(args.list_hooked).write_text("".join(name + "\n" for name in sorted(hooked)), encoding="utf-8")
        print(f"hooked functions: {len(hooked)}")
        return

    files = recomp_files()
    if not files:
        sys.exit(f"no generated sources in {GEN}")

    if args.status:
        direct = sum(len(DIRECT.findall(p.read_text(encoding="utf-8"))) for p in files)
        plain = sum(len(CALL.findall(p.read_text(encoding="utf-8"))) for p in files)
        print(f"direct calls: {direct}, calls through the weak alias: {plain}")
        return

    if args.undo:
        changed = 0
        for path in files:
            text = path.read_text(encoding="utf-8")
            new = DIRECT.sub(r"sub_\1(ctx, base)", text)
            if new != text:
                path.write_text(new, encoding="utf-8", newline="")
                changed += 1
        print(f"restored {changed} files")
        return

    duplicates = duplicate_hooks()
    if duplicates:
        for name, paths in sorted(duplicates.items()):
            print(f"{name} is hooked in more than one file: {', '.join(paths)}", file=sys.stderr)
        sys.exit("one hook would silently replace the other: keep a single definition")

    hooked = hooked_addresses()
    defined = set()
    for path in files:
        defined.update(Key(m) for m in DEFINED.findall(path.read_text(encoding="utf-8")))

    rewritten = kept = 0
    for path in files:
        text = path.read_text(encoding="utf-8")

        def replace(m):
            nonlocal rewritten, kept
            name = Key(m.group(1))
            if name in hooked or name not in defined:
                kept += 1
                return m.group(0)
            rewritten += 1
            return f"__imp__{m.group(1)}(ctx, base)"

        new = CALL.sub(replace, text)
        if new != text:
            path.write_text(new, encoding="utf-8", newline="")
    print(f"hooked functions: {len(hooked)}; calls made direct: {rewritten}; kept: {kept}")


if __name__ == "__main__":
    main()
