#!/usr/bin/env python3
"""Makes nfscarbon-shaders.zip, the shader pack of a release, from pipeline caches of played sessions.

Each input is a cache/carbon_gpu folder from an SD card (or a zip of one): its pipeline list
(<TITLE ID>.pipelines) and its SPIR-V (spirv/<key>.spv). Several inputs are joined: the lists are
merged record by record (first seen first), and only the SPIR-V files that the merged list uses go
into the pack. The NRO's own pipeline cache (.vkpc) is never taken: it is only valid for the driver
build it was made with.

The pack holds shaders/<TITLE ID>.pipelines and shaders/spirv/*.spv; the installer page copies it
into the game folder, where the renderer reads it next to the NRO (app/renderer/src/renderer.cpp,
InitializeShaderStorage). The pack is a release file, never committed to the repository.

  python3 tools/make_shader_pack.py <carbon_gpu folder or zip>... [-o nfscarbon-shaders.zip]
"""

import argparse
import struct
import sys
import zipfile
from pathlib import Path

MAGIC = 0x4C575043  # "CPWL", kWarmMagic in renderer.cpp
VERSION = 2         # kWarmVersion
SPIRV_MAGIC = 0x07230203


class Source:
    """A carbon_gpu folder or a zip of one, read through the same two calls."""

    def __init__(self, path: Path):
        self.path = path
        self.zip = zipfile.ZipFile(path) if path.is_file() else None
        self.names = {}
        if self.zip:
            for name in self.zip.namelist():
                self.names[name.replace('\\', '/').lower()] = name

    def _zip_name(self, relative: str):
        relative = relative.lower()
        for lower, name in self.names.items():
            if lower == relative or lower.endswith('/' + relative):
                return name
        return None

    def read(self, relative: str):
        if self.zip:
            name = self._zip_name(relative)
            return self.zip.read(name) if name else None
        p = self.path / relative
        return p.read_bytes() if p.is_file() else None


def read_list(data: bytes, origin: str):
    if len(data) < 12:
        raise SystemExit(f'{origin}: pipeline list too short')
    magic, version, record = struct.unpack_from('<III', data, 0)
    if magic != MAGIC or version != VERSION:
        raise SystemExit(f'{origin}: not a pipeline list of version {VERSION} '
                         f'(magic {magic:08X}, version {version})')
    if (len(data) - 12) % record:
        raise SystemExit(f'{origin}: damaged pipeline list')
    return record, [data[i:i + record] for i in range(12, len(data), record)]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('inputs', nargs='+', type=Path, help='cache/carbon_gpu folders or zips')
    parser.add_argument('-o', '--output', type=Path, default=Path('nfscarbon-shaders.zip'))
    parser.add_argument('--title-id', default='454107EC')
    args = parser.parse_args()
    list_name = f'{args.title_id.upper()}.pipelines'

    record_size = None
    records, seen = [], set()
    spirv = {}
    for path in args.inputs:
        src = Source(path)
        data = src.read(list_name)
        if data is None:
            raise SystemExit(f'{path}: no {list_name}')
        size, items = read_list(data, str(path))
        if record_size is None:
            record_size = size
        elif size != record_size:
            raise SystemExit(f'{path}: records of {size} bytes, the others have {record_size} '
                             '(caches of different renderer versions)')
        added = 0
        for r in items:
            if r not in seen:
                seen.add(r)
                records.append((r, src))
                added += 1
        print(f'{path}: {len(items)} pipelines, {added} new')

    # vs and ps are the first two fields of PipelineKey: SPIR-V cache keys, little-endian u64. A shader is
    # taken from the input whose list named it, or from any other input that has it.
    sources = [Source(p) for p in args.inputs]
    used, missing, kept = set(), set(), []
    for r, src in records:
        vs, ps = struct.unpack_from('<QQ', r, 0)
        ok = True
        for key in (vs, ps):
            if key in spirv:
                continue
            blob = None
            for candidate in [src] + sources:
                blob = candidate.read(f'spirv/{key:016x}.spv')
                if blob:
                    break
            if blob is None or len(blob) < 4 or len(blob) % 4 or struct.unpack_from('<I', blob, 0)[0] != SPIRV_MAGIC:
                missing.add(key)
                ok = False
                continue
            spirv[key] = blob
        if ok:
            used.update((vs, ps))
            kept.append(r)

    with zipfile.ZipFile(args.output, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr(f'shaders/{list_name}', struct.pack('<III', MAGIC, VERSION, record_size) + b''.join(kept))
        for key in sorted(used):
            z.writestr(f'shaders/spirv/{key:016x}.spv', spirv[key])
    total = sum(len(spirv[k]) for k in used)
    print(f'{args.output}: {len(kept)} pipelines, {len(used)} shaders ({total / 1024:.0f} KiB of SPIR-V, '
          f'{args.output.stat().st_size / 1024:.0f} KiB zipped)')
    if missing:
        print(f'left out: {len(records) - len(kept)} pipelines whose SPIR-V is not in the inputs '
              f'({len(missing)} shaders)', file=sys.stderr)


if __name__ == '__main__':
    main()
