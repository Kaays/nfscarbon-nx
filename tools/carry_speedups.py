#!/usr/bin/env python3
"""Carries what makes the Collector's Edition (USA) fast to the other editions (docs/deko3d-port.md, "Arguments in registers").

  python3 tools/carry_speedups.py [region ...]            every edition with an image, or these
  python3 tools/carry_speedups.py --registers <region>    adds the functions tools/codegen.sh found missing

For each edition, from collector_usa's files and both images (assets/guest_image_<region>.bin, written by codegen):
  - share_registers: the pieces of functions that read registers their function set. The marks go to the edition's manifest or
    overrides, and non_volatile_as_local is turned on there (tools/args_in_registers needs it, tools/codegen.sh checks it);
  - app/function_order_<region>.ld: the hot functions, by this edition's names.
Functions are found by their instructions (tools/map_edition.py). Running it again changes nothing more.
"""
import argparse
import bisect
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import map_edition as me  # noqa: E402

SOURCE = "collector_usa"
REGIONS = ["usa", "pal2", "pal", "fr", "it", "de", "es", "collector_pal"]
ENTRY = re.compile(r'^(\s*"?)(0x8[0-9A-Fa-f]{7})("?\s*=\s*)\{(.*)\}(.*)$')


def names(region):
    suffix = "" if region == "usa" else f"_{region}"
    return me.APP / f"nfscarbon_manifest{suffix}.toml", me.APP / f"overrides{suffix}.toml"


def marks(region):
    """{address: comment} of the share_registers entries of an edition."""
    out = {}
    for path in names(region):
        for line in path.read_text().splitlines():
            m = ENTRY.match(line)
            if m and "share_registers" in m.group(4):
                out[int(m.group(2), 16)] = m.group(5).strip()
    return out


def carry(addresses, source_n, other_n):
    """{address: address in the other edition or None}. The editions are one build of the game with pieces of different
    size, so the functions keep their order: a place is taken only between those of its neighbours. A wrong mark would
    break a function (tools/read_before_write.py), a missing one is found by tools/codegen.sh."""
    found = {}
    for a in addresses:  # first only what is there once
        other, how = me.find(source_n, other_n, a, 0)
        if other is not None and how.startswith(("window", "short")):
            found[a] = other

    def in_order():
        """Drops the places that break the order: the longest rising run of them stays."""
        keys, tails, back, where = sorted(found), [], {}, []
        for k in keys:
            i = bisect.bisect_left(tails, found[k])
            back[k] = where[i - 1] if i else None
            if i == len(tails):
                tails.append(found[k])
                where.append(k)
            else:
                tails[i], where[i] = found[k], k
        keep, k = set(), where[-1] if where else None
        while k is not None:
            keep.add(k)
            k = back[k]
        for k in keys:
            if k not in keep:
                del found[k]

    in_order()
    for _ in range(2):  # then the small functions with twins, where their neighbours moved to
        keys = sorted(found)
        for a in addresses:
            if a in found or not keys:
                continue
            i = bisect.bisect_left(keys, a)
            for j in sorted({max(i - 1, 0), min(i, len(keys) - 1)}, key=lambda j: abs(keys[j] - a)):
                other = a + found[keys[j]] - keys[j]
                k, q = (other - me.BASE) // 4, (a - me.BASE) // 4
                if (source_n[q:q + 16] == other_n[k:k + 16]).all():
                    found[a] = other
                    break
        in_order()
    return {a: found.get(a) for a in addresses}


def mark(region, addresses):
    """Writes share_registers for these addresses of the edition; returns how many were new."""
    manifest, overrides = names(region)
    wanted, new = set(addresses), 0
    for path in (manifest, overrides):
        lines = path.read_text().splitlines()
        for i, line in enumerate(lines):
            m = ENTRY.match(line)
            if not m or int(m.group(2), 16) not in wanted:
                continue
            wanted.discard(int(m.group(2), 16))
            if "share_registers" not in m.group(4):
                inside = ", ".join(x for x in (m.group(4).strip(), "share_registers = true") if x)
                lines[i] = f"{m.group(1)}{m.group(2)}{m.group(3)}{{ {inside} }}{m.group(5)}"
                new += 1
        path.write_text("\n".join(lines) + "\n")
    if wanted:
        lines = overrides.read_text().splitlines()
        at = next(i for i, line in enumerate(lines) if line.strip() == "[functions]") + 1
        lines[at:at] = ["# Read registers their function set (tools/carry_speedups.py)."] + [
            f'"0x{a:08X}" = {{ share_registers = true }}' for a in sorted(wanted)]
        overrides.write_text("\n".join(lines) + "\n")
        new += len(wanted)
    return new


def order(region, places):
    """app/function_order_<region>.ld from collector_usa's."""
    text = (me.APP / f"function_order_{SOURCE}.ld").read_text()
    name, out, left, seen = re.compile(r"sub_(8[0-9A-F]{7})\b"), [], set(), set()
    for line in text.splitlines():
        m = name.search(line)
        if m:
            a = int(m.group(1), 16)
            other = places.get(a)
            if other is None:
                left.add(a)
                continue
            line = name.sub(f"sub_{other:08X}", line)
            if line in seen:
                continue
            seen.add(line)
        out.append(line)
    out[1:3] = [f" * Hot functions grouped at the start of .text, hottest first: {SOURCE}'s (tools/hot_functions.py), by this",
                " * edition's names. Generated by tools/carry_speedups.py. Do not edit by hand."]
    path = me.APP / f"function_order_{region}.ld"
    path.write_text("\n".join(out) + "\n")
    return len(left)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("regions", nargs="*", metavar="region")
    p.add_argument("--registers", metavar="region")
    a = p.parse_args()
    if a.registers:
        listed = (me.APP / "codegen_registers.txt").read_text()
        addresses = {int(x, 16) for x in re.findall(r"0x8[0-9A-Fa-f]{7}", "\n".join(
            line.split("=")[0] for line in listed.splitlines()))}
        print(f"{a.registers}: {mark(a.registers, addresses)} functions marked from app/codegen_registers.txt")
        return
    image = lambda r: me.ROOT / f"assets/guest_image_{r}.bin"
    if not image(SOURCE).is_file():
        sys.exit(f"{image(SOURCE)} not found: REGION={SOURCE} bash tools/codegen.sh writes it")
    _, source_n = me.load(image(SOURCE))
    shared = marks(SOURCE)
    hot = {int(x, 16) for x in re.findall(r"sub_(8[0-9A-F]{7})\b",
                                         (me.APP / f"function_order_{SOURCE}.ld").read_text())}
    for region in a.regions or REGIONS:
        if region not in REGIONS:
            sys.exit(f"{region}: not one of {' '.join(REGIONS)}")
        if not image(region).is_file():
            print(f"{region}: left out, no {image(region).name}")
            continue
        _, other_n = me.load(image(region))
        places = carry(sorted(set(shared) | hot), source_n, other_n)
        missing = [x for x in shared if places[x] is None]
        if len(missing) * 5 > len(shared):
            print(f"{region}: only {len(shared) - len(missing)} of {len(shared)} marks found: nothing written. "
                  f"Is {image(region).name} this edition's?")
            continue
        new = mark(region, {places[x] for x in shared if places[x] is not None})
        path = names(region)[1]
        path.write_text(re.sub(r"^non_volatile_as_local = false$", "non_volatile_as_local = true",
                               path.read_text(), flags=re.M))
        left = order(region, places)
        print(f"{region}: share_registers {len(shared) - len(missing)} of {len(shared)} ({new} new); "
              f"hot functions {len(hot) - left} of {len(hot)}")
        for x in missing:
            print(f"    not found: {SOURCE} 0x{x:08X} {shared[x]}")


if __name__ == "__main__":
    main()
