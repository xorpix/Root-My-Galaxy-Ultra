#!/usr/bin/env python3
"""Derive KowSU and SukiSU Nova bridges from the verified 6.12 KernelSU bridge.

The KernelSU bridge passes its manager package to late-load. These daemons
compile in their own manager package, so remove that override in
non-executable string data. All instructions and command handling stay intact.
"""
import hashlib
import json
from pathlib import Path
import struct

SOURCE = 'dirtyfrag-android16-6.12-kernelsu.ko'
OUTPUT = 'dirtyfrag-android16-6.12-kowsu.ko'
SOURCE_SHA256 = '273335808360deb4e2d2f84e1801e5c1c2ca56ebf837f390256b993dd286b218'
OVERRIDE = b' --package-name me.weishu.kernelsu'
# Both daemons compile their own manager package. Blanking the KernelSU
# override leaves that default in place; the instruction bytes stay identical.
DERIVED = (
    ('kowsu', OUTPUT, 'com.kowx712.supermanager',
     'KowSU daemon compiled default; no package override'),
    ('sukisu', 'dirtyfrag-android16-6.12-sukisu.ko', 'com.sukisu.nova',
     'SukiSU Nova daemon compiled default; no package override'),
)


def record(data):
    return {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def variant(source):
    if record(source) != {'size': 12824, 'sha256': SOURCE_SHA256}:
        raise ValueError('Unrecognized DirtyFrag bridge; review before re-pinning')
    if (source[:7] != b'\x7fELF\x02\x01\x01'
            or struct.unpack_from('<HH', source, 16) != (1, 183)):
        raise ValueError('Expected an ARM64 relocatable bridge')
    if source.count(OVERRIDE) != 1:
        raise ValueError('Expected one manager override')
    offset = source.index(OVERRIDE)
    shoff = struct.unpack_from('<Q', source, 40)[0]
    shsize, shnum = struct.unpack_from('<HH', source, 58)
    if shsize != 64 or shoff + shsize * shnum > len(source):
        raise ValueError('Invalid ELF section table')
    sections = [struct.unpack_from('<IIQQQQIIQQ', source, shoff + i * shsize)
                for i in range(shnum)]
    containing = [s for s in sections if s[1] == 1 and s[4] <= offset
                  and offset + len(OVERRIDE) <= s[4] + s[5]]
    if len(containing) != 1 or containing[0][2] & 4:
        raise ValueError('Manager override must be in non-executable data')
    result = bytearray(source)
    result[offset:offset + len(OVERRIDE)] = b' ' * len(OVERRIDE)
    return bytes(result), offset


def prepare(project):
    folder = project / 'app/src/main/cpp/dirtyfrag/ko'
    source = (folder / SOURCE).read_bytes()
    data, offset = variant(source)
    for flavor, output, package, selection in DERIVED:
        (folder / output).write_bytes(data)
        provenance = project / 'backends' / flavor / 'dirtyfrag-bridge.json'
        provenance.parent.mkdir(parents=True, exist_ok=True)
        provenance.write_text(json.dumps({
            'schema': 1,
            'source': dict(path=SOURCE, **record(source)),
            'output': dict(path=output, **record(data)),
            'manager_package': package,
            'manager_selection': selection,
            'edit': {'file_offset': offset, 'before': OVERRIDE.decode(),
                     'after': ' ' * len(OVERRIDE)},
        }, indent=2) + '\n')


if __name__ == '__main__':
    prepare(Path(__file__).resolve().parents[1])
