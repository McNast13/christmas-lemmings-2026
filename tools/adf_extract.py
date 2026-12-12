#!/usr/bin/env python3
"""Extract all files from an AmigaDOS (OFS/FFS) ADF image.

Usage: adf_extract.py disk.adf outdir
"""
import os
import struct
import sys

BS = 512


def main(adf, out):
    d = open(adf, "rb").read()
    if d[:3] != b"DOS":
        sys.exit("not an AmigaDOS disk")
    ffs = d[3] & 1

    def blk(n):
        return d[n * BS:(n + 1) * BS]

    def u32(b, o):
        return struct.unpack(">I", b[o:o + 4])[0]

    def name_of(b):
        return b[433:433 + b[432]].decode("latin1")

    def read_file(hdr):
        h = blk(hdr)
        size = u32(h, 324)
        data = bytearray()
        if ffs:
            # walk header + extension blocks; data block pointers stored in reverse
            cur = h
            while cur is not None and len(data) < size:
                count = u32(cur, 8)
                ptrs = [u32(cur, 24 + 4 * i) for i in range(72)][::-1][:count]
                for p in ptrs:
                    data += blk(p)
                ext = u32(cur, 504)
                cur = blk(ext) if ext else None
        else:
            p = u32(h, 16)  # first data block
            while p:
                b = blk(p)
                n = u32(b, 12)
                data += b[24:24 + n]
                p = u32(b, 16)
        return bytes(data[:size])

    def walk(n, path):
        b = blk(n)
        for i in range(72):
            h = u32(b, 24 + 4 * i)
            while h:
                e = blk(h)
                nm = name_of(e)
                st = struct.unpack(">i", e[508:512])[0]
                full = os.path.join(path, nm)
                if st == 2:
                    os.makedirs(full, exist_ok=True)
                    walk(h, full)
                else:
                    with open(full, "wb") as f:
                        f.write(read_file(h))
                    print(f"{os.path.relpath(full, out)}\t{u32(e, 324)}")
                h = u32(e, 496)

    os.makedirs(out, exist_ok=True)
    walk(880, out)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
