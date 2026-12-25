#!/usr/bin/env python3
"""The release's pipeline list (out/pipeline_seed.bin) from the pipeline_list.bin of played consoles.

  python3 tools/pipeline_seed.py pipeline_list.bin [more lists] -o out/pipeline_seed.bin

Merges the lists and completes them for the resolutions they were not played at. A pipeline's key has a bit for "the whole
draw at 1x" (bit 31 of PipelineKey::fetch_pad, render/draw.cpp SasrtPlainFetchMask), which only a 720-line picture sets: a
list played at 720p alone leaves every other resolution to compile its shaders while playing, and the other way round
(docs/deko3d-port.md). The same pipeline is added in the form that is missing:
  - without the bit, for each that has it;
  - with it, for each that has not, but the generic pipelines (nothing specialised: every resolution's already).
"""
import argparse
import struct
from pathlib import Path

HEADER = struct.Struct("<4sIII")  # magic, version, key size, vertex streams (render/pipeline.cpp ListHeader)
VERSION, KEY_SIZE, STREAMS = 9, 472, 16
ALPHA_FUNC, FETCH_PAD = 180, 208  # offsets of PipelineKey::alpha_func and ::fetch_pad
ONE_X = 1 << 31


def read(path):
    data = Path(path).read_bytes()
    if len(data) < HEADER.size or HEADER.unpack_from(data) != (b"RNPL", VERSION, KEY_SIZE, STREAMS):
        raise SystemExit(f"{path}: not a pipeline list of version {VERSION} (key {KEY_SIZE} bytes): update this tool")
    at, records = HEADER.size, []
    while at + 4 <= len(data):
        (size,) = struct.unpack_from("<I", data, at)
        at += 4
        if size < KEY_SIZE or at + size > len(data):
            print(f"{path}: cut short after {len(records)} pipelines (the console was writing): the rest is left out")
            break
        records.append(data[at:at + size])
        at += size
    return data[:HEADER.size], records


def pad(record):
    return struct.unpack_from("<I", record, FETCH_PAD)[0]


def with_pad(record, value):
    return record[:FETCH_PAD] + struct.pack("<I", value) + record[FETCH_PAD + 4:]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("lists", nargs="+")
    p.add_argument("-o", "--out", default="out/pipeline_seed.bin")
    a = p.parse_args()
    header, merged = None, {}
    for path in a.lists:
        header, records = read(path)
        before = len(merged)
        merged.update(dict.fromkeys(records))
        print(f"{path}: {len(records)} pipelines, {len(merged) - before} new")
    scaled = native = 0
    for r in list(merged):
        if pad(r) & ONE_X:
            twin = with_pad(r, pad(r) & ~ONE_X)
            scaled += twin not in merged
        elif pad(r) or any(r[ALPHA_FUNC:ALPHA_FUNC + 4]):
            twin = with_pad(r, pad(r) | ONE_X)
            native += twin not in merged
        else:
            continue
        merged.setdefault(twin)
    print(f"added for other resolutions: {scaled}; for 720p: {native}")
    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(header + b"".join(struct.pack("<I", len(r)) + r for r in merged))
    print(f"{out}: {len(merged)} pipelines, {out.stat().st_size} bytes. Beside the NRO; made from play, not committed.")


if __name__ == "__main__":
    main()
