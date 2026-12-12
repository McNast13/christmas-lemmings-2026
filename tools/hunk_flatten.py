#!/usr/bin/env python3
"""Load an AmigaOS hunk executable and write a relocated flat memory image.

Hunks are placed contiguously from BASE (8-byte aligned, plus the 8-byte
segment-list header AmigaOS puts before each hunk, so code addresses match a
real LoadSeg layout closely). Writes <out>.bin and prints a hunk map.

Usage: hunk_flatten.py exe out_prefix [base_hex]
"""
import struct
import sys

HUNK_UNIT, HUNK_NAME, HUNK_CODE, HUNK_DATA, HUNK_BSS = 0x3E7, 0x3E8, 0x3E9, 0x3EA, 0x3EB
HUNK_RELOC32, HUNK_SYMBOL, HUNK_DEBUG, HUNK_END, HUNK_HEADER = 0x3EC, 0x3F0, 0x3F1, 0x3F2, 0x3F3
HUNK_DREL32, HUNK_RELOC32SHORT = 0x3F7, 0x3FC
TYPES = {HUNK_CODE: "CODE", HUNK_DATA: "DATA", HUNK_BSS: "BSS"}


def main(path, out, base=0x10000):
    d = open(path, "rb").read()
    pos = 0

    def rd():
        nonlocal pos
        v = struct.unpack(">I", d[pos:pos + 4])[0]
        pos += 4
        return v

    if rd() != HUNK_HEADER:
        sys.exit("not a hunk executable")
    while rd():  # resident library names (none expected)
        pass
    n = rd()
    first, last = rd(), rd()
    sizes = []
    for _ in range(last - first + 1):
        v = rd()
        mem = v >> 30
        if mem == 3:
            rd()
        sizes.append(((v & 0x3FFFFFFF) * 4, mem))

    addrs, a = [], base
    for sz, _ in sizes:
        a += 8  # seglist header (size + next BPTR)
        addrs.append(a)
        a = (a + sz + 7) & ~7
    img = bytearray(a - base)
    kinds = [None] * len(sizes)

    h = 0
    while pos < len(d):
        t = rd() & 0x3FFFFFFF
        if t in (HUNK_CODE, HUNK_DATA):
            cnt = rd() * 4
            o = addrs[h] - base
            img[o:o + cnt] = d[pos:pos + cnt]
            pos += cnt
            kinds[h] = TYPES[t]
        elif t == HUNK_BSS:
            rd()
            kinds[h] = "BSS"
        elif t == HUNK_RELOC32:
            while True:
                cnt = rd()
                if not cnt:
                    break
                target = rd()
                for _ in range(cnt):
                    off = addrs[h] - base + rd()
                    v = struct.unpack(">I", img[off:off + 4])[0]
                    img[off:off + 4] = struct.pack(">I", (v + addrs[target]) & 0xFFFFFFFF)
        elif t in (HUNK_RELOC32SHORT, HUNK_DREL32):
            words = 0
            while True:
                cnt = struct.unpack(">H", d[pos:pos + 2])[0]; pos += 2; words += 1
                if not cnt:
                    break
                target = struct.unpack(">H", d[pos:pos + 2])[0]; pos += 2; words += 1
                for _ in range(cnt):
                    off = addrs[h] - base + struct.unpack(">H", d[pos:pos + 2])[0]
                    pos += 2; words += 1
                    v = struct.unpack(">I", img[off:off + 4])[0]
                    img[off:off + 4] = struct.pack(">I", (v + addrs[target]) & 0xFFFFFFFF)
            if words & 1:
                pos += 2
        elif t in (HUNK_SYMBOL,):
            while True:
                nl = rd()
                if not nl:
                    break
                pos += nl * 4 + 4
        elif t in (HUNK_DEBUG, HUNK_NAME, HUNK_UNIT):
            pos += rd() * 4
        elif t == HUNK_END:
            h += 1
        else:
            sys.exit(f"unknown hunk type {t:#x} at {pos - 4:#x}")

    open(out + ".bin", "wb").write(img)
    mem_names = ["ANY", "CHIP", "FAST", "EXT"]
    with open(out + ".map", "w") as f:
        for i, ((sz, mem), ad) in enumerate(zip(sizes, addrs)):
            line = f"hunk {i}: {kinds[i] or '?':4} {mem_names[mem]:4} {ad:#010x}-{ad + sz:#010x} ({sz} bytes)"
            print(line)
            f.write(line + "\n")
    print(f"image base {base:#x}, entry {addrs[0]:#x}, size {len(img)}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x10000)
