#!/usr/bin/env python3
"""Pack libpmsoft/presets/*.milk into libpmsoft/presets.bin, which the build embeds.

Run this after adding or removing a preset and commit both. The build itself needs no Python.
presets.bin is left uncompressed on purpose: the RPX that wut builds is already zlib-compressed.

Format, big-endian: b"PMB1", u32 count, then for each preset in name order:
u16 name length, name (UTF-8, no NUL), u32 text length, text (the file's bytes, unchanged).

  python3 tools/pack-presets.py           write presets.bin
  python3 tools/pack-presets.py --check   exit 1 if presets.bin is out of date
"""
from pathlib import Path
import struct
import sys

here = Path(__file__).resolve().parents[1]
files = sorted((here / 'presets').glob('*.milk'), key=lambda p: p.name)
assert files, 'no presets in libpmsoft/presets'
out = bytearray(b'PMB1' + struct.pack('>I', len(files)))
for p in files:
    name = p.name.encode('utf-8')
    text = p.read_bytes()
    assert len(name) < 65536
    out += struct.pack('>H', len(name)) + name + struct.pack('>I', len(text)) + text
target = here / 'presets.bin'
if '--check' in sys.argv[1:]:
    if not target.exists() or target.read_bytes() != bytes(out):
        sys.exit('presets.bin is out of date: run python3 libpmsoft/tools/pack-presets.py')
    print(f'presets.bin is up to date ({len(files)} presets)')
else:
    target.write_bytes(out)
    print(f'wrote presets.bin: {len(files)} presets, {len(out)} bytes')
