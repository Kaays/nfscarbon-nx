#!/usr/bin/env python3
"""Makes another edition's PGO profile out of the one played on collector_usa (docs/deko3d-port.md, "The other editions").

  REGION=<region> bash tools/codegen.sh          (first: app/generated has to be this edition's)
  python3 tools/carry_profile.py <region> [--from collector_usa]
  REGION=<region> PGO=use bash tools/build.sh

The editions are one game, built with small differences: a function has the same flow in all of them, under another address and
often in another generated file. GCC finds a function's counts by a number made from its name, and takes them only when the
checksum of its flow is the same. So this pairs the functions of both images (assets/guest_image_<region>.bin) and writes the
counts again under the names, and into the files, of this edition: pgo_<region>/. The renderer's and the port's own files are
the same sources and are copied. A function that does differ, or a wrong pair, fails GCC's checksum and is built without a
profile; so are the hooks' functions that only their own file sees (GCC numbers those by the file's path).

Reads the .gcda files as GCC 12 and later write them. A played profile in pgo_<region>/ is kept as pgo_<region>_before1/.
"""
import argparse
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import map_edition as me  # noqa: E402

DATA, FUNCTION, SUMMARY = 0x67636461, 0x01000000, 0xA1000000
RECOMP = re.compile(r"nfscarbon_recomp\.(\d+)\.cpp\.gcda$")
DEFINED = re.compile(r'^(?:DEFINE_REX_FUNC\((\w+)\)|extern "C" [\w ]*?(__fast_\w+)\()', re.M)
ADDRESS = re.compile(r"sub_(8[0-9A-F]{7})")

TABLE = []
for _i in range(256):
    _c = _i << 24
    for _ in range(8):
        _c = ((_c << 1) ^ 0x04C11DB7 if _c & 0x80000000 else _c << 1) & 0xFFFFFFFF
    TABLE.append(_c)


def ident(name):
    """GCC's number for a function other files can call (coverage.cc coverage_compute_profile_id)."""
    c = 0
    for b in name.encode() + b"\0":
        c = ((c << 8) & 0xFFFFFFFF) ^ TABLE[(c >> 24) ^ b]
    return c & 0x7FFFFFFF


def read(path):
    """(header words, summary words or None, {ident: the function's record and counters as bytes})"""
    d = path.read_bytes()
    w = struct.unpack(f"<{len(d) // 4}I", d[:len(d) // 4 * 4])
    if len(w) < 4 or w[0] != DATA:
        raise SystemExit(f"{path}: not a .gcda file")
    summary, functions, i, now, start = None, {}, 4, None, 0
    while i + 1 < len(w) and w[i]:
        tag, length = w[i], struct.unpack("<i", struct.pack("<I", w[i + 1]))[0]
        end = i + 2 + (length // 4 if length > 0 else 0)  # (a negative length: counters that are all zero)
        if tag in (FUNCTION, SUMMARY) and now is not None:
            functions[now] = d[start * 4:i * 4]
            now = None
        if tag == SUMMARY:
            summary = w[i + 2:end]
        elif tag == FUNCTION and length > 0:
            now, start = w[i + 2], i
        i = end
    if now is not None:
        functions[now] = d[start * 4:i * 4]
    return w[:4], summary, functions


def write(path, header, summary, records):
    records = list({data[8:12]: data for data in reversed(records)}.values())[::-1]  # one of each number (the first)
    out = [struct.pack("<4I", *header), struct.pack(f"<{2 + len(summary)}I", SUMMARY, len(summary) * 4, *summary)]
    path.write_bytes(b"".join(out + records) + bytes(4))


def pair(addresses, here_n, there_n):
    """{address of this edition: the same function's in the other}. The functions keep their order, so each is looked for
    where the one before it moved to, and in the image only when it is not there."""
    out, delta = {}, 0
    for i, a in enumerate(addresses):
        k = (a - me.BASE) // 4
        n = min(16, (addresses[i + 1] - a) // 4 if i + 1 < len(addresses) else 16)
        there = k + delta // 4
        if n > 0 and 0 <= there and there + n <= len(there_n) and (here_n[k:k + n] == there_n[there:there + n]).all():
            if n >= 6:
                out[a] = a + delta
                continue
        if n >= 6:
            other, how = me.find(here_n, there_n, a, delta)
            if other is not None and how.startswith(("window", "short")):
                delta = other - a
                out[a] = other
                continue
        if n > 0 and 0 <= there and there + n <= len(there_n) and (here_n[k:k + n] == there_n[there:there + n]).all():
            out[a] = a + delta  # a function of a few instructions, beside the one before it
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("region")
    p.add_argument("--from", dest="source", default="collector_usa")
    a = p.parse_args()
    if a.region == a.source:
        sys.exit(f"{a.region} is the edition the profile comes from")
    generated = me.APP / "generated"
    if (generated / "REGION").read_text().strip() != a.region:
        sys.exit(f"app/generated is not {a.region}'s: REGION={a.region} bash tools/codegen.sh first")
    source_dir, out_dir = me.ROOT / f"pgo_{a.source}", me.ROOT / f"pgo_{a.region}"
    profiles = sorted(source_dir.glob("*.gcda"))
    if not profiles:
        sys.exit(f"no .gcda files in {source_dir}")

    # The functions of this edition, by generated file.
    files, addresses = {}, set()
    for path in (generated / "default").glob("nfscarbon_recomp.*.cpp"):
        names = [x or y for x, y in DEFINED.findall(path.read_text())]
        files[int(path.name.split(".")[1])] = names
        addresses.update(int(x, 16) for n in names for x in ADDRESS.findall(n))
    _, here_n = me.load(me.ROOT / f"assets/guest_image_{a.region}.bin")
    _, there_n = me.load(me.ROOT / f"assets/guest_image_{a.source}.bin")
    pairs = pair(sorted(addresses), here_n, there_n)
    print(f"{a.region}: {len(pairs)} of {len(addresses)} functions paired with {a.source}'s")

    # The counts.
    counts, by_file, header, summary, sample, others = {}, {}, None, None, None, []
    whole_files = {}
    for path in profiles:
        h, s, functions = read(path)
        if s and (summary is None or s[-1] > summary[-1]):
            summary = s
        if RECOMP.search(path.name):
            header, sample = header or h, sample or path.name
            for k, data in functions.items():
                counts[k] = data
                by_file[k] = by_file.get(k, path.name)
            whole_files[path.name] = functions
        else:
            others.append((path, h, s, functions))
    if not counts:
        sys.exit(f"no profile of the generated code in {source_dir}")

    mark = out_dir / "CARRIED"  # app/CMakeLists.txt looks for it
    if out_dir.is_dir() and any(out_dir.glob("*.gcda")):
        if mark.is_file():
            for f in out_dir.glob("*.gcda"):  # this tool's own from before
                f.unlink()
        else:
            n = 1
            while (before := me.ROOT / f"pgo_{a.region}_before{n}").exists():
                n += 1
            out_dir.rename(before)
            print(f"the profile that was in pgo_{a.region}/ is in {before.name}/ now")
    out_dir.mkdir(exist_ok=True)
    mark.write_text(f"made from pgo_{a.source}/ by tools/carry_profile.py\n")

    def renamed(name):
        """The same function's name in the source edition, or None."""
        m = ADDRESS.search(name)
        if not m:
            return name
        there = pairs.get(int(m.group(1), 16))
        return None if there is None else name[:m.start(1)] + f"{there:08X}" + name[m.end(1):]

    def record(data, name):
        return data[:8] + struct.pack("<I", ident(name)) + data[12:]

    # The small C++ functions of the headers are in every file, with that file's counts: those of the file most of the
    # functions come from.
    game = {ident(p + n) for n in (renamed(x) for names in files.values() for x in names) if n for p in ("", "__imp__")}
    used = 0
    for number, names in sorted(files.items()):
        records, came_from = [], defaultdict(int)
        for name in dict.fromkeys(v for n in names for v in (n, "__imp__" + n)):
            there = renamed(name)
            data = counts.get(ident(there)) if there else None
            if data is not None:
                records.append(record(data, name))
                came_from[by_file[ident(there)]] += 1
        used += len(records)
        if records:
            # (Not under a number of this file's own functions: a source function without a pair can have the address, so the
            # name, of another function here, and GCC stops at a file with two records of one number.)
            nearest = whole_files[max(came_from, key=came_from.get)]
            taken = {ident(p + n) for n in names for p in ("", "__imp__")}
            records += [data for k, data in nearest.items() if k not in game and k not in taken]
            write(out_dir / RECOMP.sub(f"nfscarbon_recomp.{number}.cpp.gcda", sample), header, summary, records)

    # The port's own files. The hooks' sources are translated for each edition (tools/region_sources.py): in app/src/ for usa,
    # src_<region>/ for another; their hooks are named by address.
    hooks = {}
    for x in sorted(addresses):
        there = pairs.get(x)
        if there is not None:
            for prefix in ("", "__imp__", "__fast_"):
                hooks[ident(f"{prefix}sub_{there:08X}")] = ident(f"{prefix}sub_{x:08X}")
    sources = [line.strip() for line in (me.APP / "hooks_usa.txt").read_text().splitlines() if line.startswith("src/")]
    copied = 0
    for path, h, s, functions in others:
        name = path.name
        for rel in sources:
            flat = f"#src_{a.source}#{Path(rel).name}."
            if a.source != "usa" and flat in name:
                here = "#" + (rel.replace("/", "#") if a.region == "usa" else f"src_{a.region}#{Path(rel).name}") + "."
                name = name.replace(flat, here)
                functions = {hooks.get(k, k): d[:8] + struct.pack("<I", hooks.get(k, k)) + d[12:]
                             for k, d in functions.items()}
        write(out_dir / name, h, s or summary, list(functions.values()))
        copied += 1
    print(f"pgo_{a.region}/: counts of {used} generated functions ({len(counts)} in the source, small C++ ones of the headers "
          f"among them), {copied} files of the port")


if __name__ == "__main__":
    main()
