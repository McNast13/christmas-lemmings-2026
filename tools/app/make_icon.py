#!/usr/bin/env python3
"""Make the app icon (.icns) from the game's own menu art: the Santa-hat lemming above the LEVEL
sign in the Icons picture. Run at build time.

  python3 tools/app/make_icon.py <game data dir> <out.icns | out.ico>   (needs macOS: sips)
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


X0, Y0, W, H = 290, 102, 84, 42      # crop in the 640x192 hi-res picture (a row is 2 pixels tall)
SIZE, INSET, RADIUS = 1024, 100, 185  # macOS icon grid: 824 px rounded square on a 1024 canvas


def read_ilbm(d):
    """IFF ILBM (with or without the FORM header, ByteRun1 or plain): (width, pixels, palette)."""
    o, end = (12, 8 + struct.unpack('>I', d[4:8])[0]) if d[:4] == b'FORM' else (4, len(d))
    pal, body = [], b''
    while o + 8 <= end:
        t, n = d[o:o + 4], struct.unpack('>I', d[o + 4:o + 8])[0]
        c = d[o + 8:o + 8 + n]
        if t == b'BMHD':
            w, h, _, _, planes, _, comp = struct.unpack('>HHhhBBB', c[:11])
        elif t == b'CMAP':
            pal = [tuple(c[i:i + 3]) for i in range(0, n // 3 * 3, 3)]
        elif t == b'BODY':
            body = c
        o += 8 + n + (n & 1)
    bpr = (w + 15) // 16 * 2
    need = bpr * planes * h
    if comp == 1:
        out, i = bytearray(), 0
        while len(out) < need and i < len(body):
            n = body[i]
            i += 1
            if n < 128:
                out += body[i:i + n + 1]
                i += n + 1
            elif n > 128:
                out += bytes([body[i]]) * (257 - n)
                i += 1
    else:
        out = bytearray(body)
    out = out[:need].ljust(need, b'\0')
    px = bytearray(w * h)
    for y in range(h):
        for p in range(planes):
            row = (y * planes + p) * bpr
            for x in range(w):
                if out[row + (x >> 3)] & (0x80 >> (x & 7)):
                    px[y * w + x] |= 1 << p
    return w, px, pal


def write_ico(master, out, tmp):
    """Windows .ico holding PNG images (16 to 256 px), resized from the master with sips."""
    images = []
    for s in (16, 24, 32, 48, 64, 128, 256):
        p = os.path.join(tmp, f'ico_{s}.png')
        subprocess.run(['sips', '-z', str(s), str(s), master, '--out', p], check=True, stdout=subprocess.DEVNULL)
        images.append((s, open(p, 'rb').read()))
    head = struct.pack('<HHH', 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries, blobs = b'', b''
    for s, png in images:
        entries += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(png), offset + len(blobs))
        blobs += png
    with open(out, 'wb') as f:
        f.write(head + entries + blobs)


def main():
    data, out = sys.argv[1], sys.argv[2]
    width, px, pal = read_ilbm(open(os.path.join(data, 'Icons'), 'rb').read())
    inner = SIZE - 2 * INSET
    rows = []
    for y in range(SIZE):
        row = bytearray(SIZE * 4)
        for x in range(SIZE):
            ix, iy = x - INSET, y - INSET
            if not (0 <= ix < inner and 0 <= iy < inner):
                continue
            # rounded corners
            cx = min(ix, inner - 1 - ix)
            cy = min(iy, inner - 1 - iy)
            if cx < RADIUS and cy < RADIUS and (RADIUS - cx) ** 2 + (RADIUS - cy) ** 2 > RADIUS ** 2:
                continue
            sx = X0 + ix * W // inner
            sy = Y0 + iy * H // inner
            r, g, b = pal[px[sy * width + sx]]
            row[x * 4:x * 4 + 4] = bytes((r, g, b, 255))
        rows.append(bytes(row))
    raw = b''.join(b'\0' + r for r in rows)

    def chunk(t, c):
        return struct.pack('>I', len(c)) + t + c + struct.pack('>I', zlib.crc32(t + c) & 0xFFFFFFFF)
    tmp = tempfile.mkdtemp()
    try:
        master = os.path.join(tmp, 'icon.png')
        with open(master, 'wb') as f:
            f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', SIZE, SIZE, 8, 6, 0, 0, 0))
                    + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))
        if out.endswith('.ico'):
            write_ico(master, out, tmp)
            return
        iconset = os.path.join(tmp, 'icon.iconset')
        os.mkdir(iconset)
        for s in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                name = f'icon_{s}x{s}{"@2x" if scale == 2 else ""}.png'
                subprocess.run(['sips', '-z', str(s * scale), str(s * scale), master, '--out',
                                os.path.join(iconset, name)], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['iconutil', '-c', 'icns', iconset, '-o', out], check=True)
    finally:
        shutil.rmtree(tmp)


if __name__ == '__main__':
    main()
