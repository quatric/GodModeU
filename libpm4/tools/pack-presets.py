#!/usr/bin/env python3
"""Packs presets/*/*.milk into presets.bin, which presets_blob.c embeds in libpm4.

presets.bin: "PM4P", then a little-endian u32 count, then for each preset (sorted by path) a u16 name length,
the name (folder/file without .milk, UTF-8), a u32 data length and the .milk file as it is. Committed, so the
build needs no Python: run this again after changing presets/."""
import os, struct
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.join(here, '..', 'presets')
items = []
for d, _, fs in os.walk(root):
    for f in fs:
        if f.endswith('.milk'):
            p = os.path.join(d, f)
            items.append((os.path.relpath(p, root)[:-5].replace(os.sep, '/'), open(p, 'rb').read()))
items.sort()
with open(os.path.join(here, '..', 'presets.bin'), 'wb') as o:
    o.write(b'PM4P' + struct.pack('<I', len(items)))
    for name, data in items:
        n = name.encode('utf-8')
        o.write(struct.pack('<H', len(n)) + n + struct.pack('<I', len(data)) + data)
print(len(items), 'presets')
