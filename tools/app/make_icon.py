#!/usr/bin/env python3
"""Make the app icon (.icns) from the game's own menu art: the Santa-hat lemming above the LEVEL
sign in the Icons picture. Run at build time so no game art is committed.

  python3 tools/app/make_icon.py <game data dir> <out.icns>
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'modkit'))
import modkit  # noqa: E402

X0, Y0, W, H = 290, 102, 84, 42      # crop in the 640x192 hi-res picture (a row is 2 pixels tall)
SIZE, INSET, RADIUS = 1024, 100, 185  # macOS icon grid: 824 px rounded square on a 1024 canvas


def main():
    data, out = sys.argv[1], sys.argv[2]
    pic = modkit.Ilbm(open(os.path.join(data, 'Icons'), 'rb').read())
    px, pal = pic.pixels(), pic.pal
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
            r, g, b = pal[px[sy * pic.w + sx]]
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
