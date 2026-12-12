#!/usr/bin/env python3
"""Unpack the New Year Lemmings 1992 disk image into plain files, once. After this the game runs
from the files and the disk image is no longer used.

  python3 tools/unpack_disk.py [disk.adf] [out_dir]
  defaults: gamefiles/newyear1992.adf -> gamefiles/data

Writes:
  loader.bin           the 4 KB second-stage loader the boot block reads from disk offset 0xBB200
  level1.lvl..5.lvl    level data, 2048 bytes each (standard Lemmings level format)
  <name>               every file in the disk's file table (Code, Icons, Ground1, tune1, ...)

The disk has a custom layout (no AmigaDOS filesystem): a file table at 0x400 (12-byte name,
4-byte length), files back to back. The game's disk routine is replaced by native code
(src/amiga/gamedata.c) that serves these files and rebuilds the file table the game asks for.
This script checks that rebuilt table is identical to the one on the disk.
"""
import hashlib
import os
import struct
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
SHA1 = '281d3980ded41ec39af00c09ddf56a600f16bd3a'
FIRST = 'GASTONSPLATT'          # table entry covering boot block, table and levels (not a real file)


def rebuilt_table(names, sizes, level1):
    """What src/amiga/gamedata.c returns for "read file table": disk bytes 0x400-0x13FF."""
    t = bytearray(b'\xff' * 0x1000)
    o = 0
    for name, size in [(FIRST, 0x32C00)] + list(zip(names, sizes)):
        raw = name.encode('latin1')
        t[o:o + 12] = (raw + b'\0' + b'\xff' * 12)[:12] if len(raw) < 12 else raw[:12]
        t[o + 12:o + 16] = struct.pack('>I', size)
        o += 16
    t[0x800:0x1000] = level1
    return bytes(t)


def main():
    adf = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'gamefiles', 'newyear1992.adf')
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'gamefiles', 'data')
    d = open(adf, 'rb').read()
    if hashlib.sha1(d).hexdigest() != SHA1:
        sys.exit(f'error: {adf} is not the expected New Year Lemmings 1992 disk (sha1 {SHA1})')
    os.makedirs(out, exist_ok=True)

    names, sizes, off = [], [], 0
    for k in range(0x400, 0x800, 16):
        if d[k] == 0xFF:
            break
        name = d[k:k + 12].split(b'\0')[0].split(b'\xff')[0].decode('latin1')
        size = struct.unpack('>I', d[k + 12:k + 16])[0]
        if name != FIRST:
            open(os.path.join(out, name), 'wb').write(d[off:off + size])
            names.append(name)
            sizes.append(size)
        off += size
    for n in range(5):
        open(os.path.join(out, f'level{n + 1}.lvl'), 'wb').write(d[0xC00 + n * 0x800:0x1400 + n * 0x800])
    open(os.path.join(out, 'loader.bin'), 'wb').write(d[0xBB200:0xBC200])

    if rebuilt_table(names, sizes, d[0xC00:0x1400]) != d[0x400:0x1400]:
        sys.exit('error: rebuilt file table differs from the disk')
    print(f'unpacked {len(names)} files, 5 levels and the loader into {os.path.relpath(out, ROOT)}')
    print('file order (for src/amiga/gamedata.c): ' + ' '.join(names))


if __name__ == '__main__':
    main()
