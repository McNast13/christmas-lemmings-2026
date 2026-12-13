#!/usr/bin/env python3
"""Mod kit for New Year Lemmings 1992: export the level settings and the IFF pictures from the
game files into editable files, then build a modified copy of the game files.

  python3 tools/modkit/modkit.py extract   -> gamefiles/mod/levels.txt, gamefiles/mod/art/*.png
  python3 tools/modkit/modkit.py build     -> gamefiles/data_mod/ (play: --data gamefiles/data_mod)

The originals in gamefiles/data (from tools/unpack_disk.py) are never changed. Only things that
changed are rewritten, so a build with no edits gives files identical to the originals.
Standard library only.

Banner: banner.txt (optional, written by you): the whole list of the menu's scrolling banner,
one "N = text" line per message, numbered 1, 2, 3... in order, up to 40 characters each
(centred). The game has 15 messages in 660 bytes; each message takes 4 bytes plus its text and
centring spaces, so more, shorter messages fit. The list sits inside the packed Code file, so the
game files are not changed: banner.txt is copied into data_mod and the game writes the list into
memory once its own is unpacked (src/amiga/gamedata.c).

Levels: levelN.lvl, standard Lemmings format (2048 bytes): release rate, lemmings, to save,
minutes, eight skill counts, title in the last 32 bytes.

Pictures: every picture file keeps its exact size, because the game has addresses inside some of
them hard-coded (Icons carries animation frames after the picture, used from a fixed offset).
The game finds BODY by name, decodes exactly BODY-length bytes with fixed dimensions, and
ignores the palette in the file (colours are set by the game code). So an edited picture is
written as BMHD + CMAP + BODY, the paint program's extra chunks (colour cycling, settings) are
dropped to make room, and any space left is zero padding. An edit fails if the re-packed
picture is bigger than the original: flat areas pack small, fine detail and dithering pack large.
"""
import os
import shutil
import struct
import sys
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
DATA = os.path.join(ROOT, 'gamefiles', 'data')
OUT = os.path.join(ROOT, 'gamefiles', 'data_mod')
MOD = os.path.join(ROOT, 'gamefiles', 'mod')
LEVEL_SIZE = 0x800
NUM_LEVELS = 5            # 4 played levels plus a 5th present in the game files

PICTURES = {
    'Icons': 'main menu: logo and the five signs',
    'loadpic': 'loading picture',
    'Psygnosis': 'Psygnosis title screen',
    'dmalogo': 'DMA Design title screen',
    'rampic': '"Expansion RAM detected" screen',
}
SKILLS = ['climbers', 'floaters', 'bombers', 'blockers', 'builders', 'bashers', 'miners', 'diggers']
LIMITS = {'release_rate': (1, 99), 'lemmings': (1, 100), 'to_save': (0, 100), 'minutes': (1, 9)}
LIMITS.update({s: (0, 99) for s in SKILLS})


def die(msg):
    sys.exit('error: ' + msg)


# ---------------------------------------------------------------- PNG
def png_write(path, w, h, pixels, pal):
    """Indexed PNG, so paint programs keep the picture's own palette."""
    raw = b''.join(b'\0' + bytes(pixels[y * w:(y + 1) * w]) for y in range(h))

    def chunk(t, c):
        return struct.pack('>I', len(c)) + t + c + struct.pack('>I', zlib.crc32(t + c) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0))
                + chunk(b'PLTE', b''.join(bytes(c) for c in pal)) + chunk(b'IDAT', zlib.compress(raw, 9))
                + chunk(b'IEND', b''))


def png_read(path):
    """Returns (w, h, rows of RGB tuples). Handles 8-bit grey/RGB/RGBA/indexed and 1/2/4-bit indexed."""
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        die(f'{path}: not a PNG file')
    o, idat, plte = 8, b'', None
    while o < len(d):
        n = struct.unpack('>I', d[o:o + 4])[0]
        t, c = d[o + 4:o + 8], d[o + 8:o + 8 + n]
        if t == b'IHDR':
            w, h, depth, ctype, _, _, inter = struct.unpack('>IIBBBBB', c)
        elif t == b'PLTE':
            plte = [tuple(c[i:i + 3]) for i in range(0, len(c), 3)]
        elif t == b'IDAT':
            idat += c
        o += 12 + n
    if inter:
        die(f'{path}: interlaced PNGs are not supported, save it without interlacing')
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    if depth != 8 and not (ctype == 3 and depth in (1, 2, 4)):
        die(f'{path}: unsupported PNG format (bit depth {depth}); save as 8-bit RGB or indexed')
    bpp = max(1, chans * depth // 8)
    stride = (w * chans * depth + 7) // 8
    raw = zlib.decompress(idat)
    rows, prev = [], bytearray(stride)
    for y in range(h):
        ft = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ft == 1:
                line[i] = (line[i] + a) & 255
            elif ft == 2:
                line[i] = (line[i] + b) & 255
            elif ft == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        if ctype == 3:
            per = 8 // depth
            idx = [(line[x // per] >> (8 - depth * (x % per + 1))) & ((1 << depth) - 1) for x in range(w)]
            rows.append([plte[i] for i in idx])
        elif ctype == 0:
            rows.append([(line[x],) * 3 for x in range(w)])
        elif ctype == 4:
            rows.append([(line[2 * x],) * 3 for x in range(w)])
        else:
            rows.append([tuple(line[x * chans:x * chans + 3]) for x in range(w)])
    return w, h, rows


# ---------------------------------------------------------------- IFF ILBM
class Ilbm:
    def __init__(self, data):
        self.data = data
        if data[:4] == b'FORM':
            self.form, o = True, 12
            end = 8 + struct.unpack('>I', data[4:8])[0]
        elif data[:4] == b'ILBM':          # loadpic is stored without the FORM header
            self.form, o, end = False, 4, len(data)
        else:
            die('not an IFF picture')
        self.end = end
        self.pal = []
        while o + 8 <= end:
            t, n = data[o:o + 4], struct.unpack('>I', data[o + 4:o + 8])[0]
            c = data[o + 8:o + 8 + n]
            if t == b'BMHD':
                self.w, self.h, _, _, self.np, self.mask, self.comp = struct.unpack('>HHhhBBB', c[:11])
            elif t == b'CMAP':
                self.pal = [tuple(c[i:i + 3]) for i in range(0, n // 3 * 3, 3)]
            elif t == b'BODY':
                self.body_at, self.body_len = o, n
            o += 8 + n + (n & 1)
        self.bpr = (self.w + 15) // 16 * 2
        self.planes = self.np + (1 if self.mask == 1 else 0)
        if self.mask == 1:
            die('pictures with a mask plane are not supported')

    def pixels(self):
        body = self.data[self.body_at + 8:self.body_at + 8 + self.body_len]
        need = self.bpr * self.planes * self.h
        if self.comp == 1:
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
        px = bytearray(self.w * self.h)
        for y in range(self.h):
            for p in range(self.np):
                row = (y * self.planes + p) * self.bpr
                bit = 1 << p
                for x in range(self.w):
                    if out[row + (x >> 3)] & (0x80 >> (x & 7)):
                        px[y * self.w + x] |= bit
        return px

    def chunk(self, name):
        o = 12 if self.form else 4
        while o + 8 <= self.end:
            n = struct.unpack('>I', self.data[o + 4:o + 8])[0]
            if self.data[o:o + 4] == name:
                return self.data[o:o + 8 + n + (n & 1)]
            o += 8 + n + (n & 1)
        return b''

    def with_pixels(self, px):
        """New file bytes, same size as the original. Returns (bytes, spare) or (None, overflow)."""
        rows = []
        for y in range(self.h):
            for p in range(self.np):
                row = bytearray(self.bpr)
                bit = 1 << p
                for x in range(self.w):
                    if px[y * self.w + x] & bit:
                        row[x >> 3] |= 0x80 >> (x & 7)
                rows.append(bytes(row))
        body = b''.join(byterun1(r) for r in rows) if self.comp == 1 else b''.join(rows)
        head = self.data[:12] if self.form else self.data[:4]
        new = head + self.chunk(b'BMHD') + self.chunk(b'CMAP') + b'BODY' + struct.pack('>I', len(body)) + body
        if len(body) & 1:
            new += b'\0'
        spare = self.end - len(new)
        if spare < 0:
            return None, -spare
        return new + bytes(spare) + self.data[self.end:], spare


def byterun1(row):
    out, i, n = bytearray(), 0, len(row)
    while i < n:
        j = i
        while j + 1 < n and row[j + 1] == row[i] and j - i < 127:
            j += 1
        if j > i:                                   # run of 2..128
            out += bytes([257 - (j - i + 1), row[i]])
            i = j + 1
            continue
        j = i                                       # literals until a run of 3 or the 128 limit
        while j < n and j - i < 128 and not (j + 2 < n and row[j] == row[j + 1] == row[j + 2]):
            j += 1
        out += bytes([j - i - 1]) + row[i:j]
        i = j
    return bytes(out)


# ---------------------------------------------------------------- levels text
def level_path(base, k):
    return os.path.join(base, f'level{k + 1}.lvl')


def level_fields(k):
    d = read(level_path(DATA, k))
    w = struct.unpack('>12H', d[:24])
    f = {'title': d[0x7E0:0x800].decode('latin1').strip(),
         'release_rate': w[0], 'lemmings': w[1], 'to_save': w[2], 'minutes': w[3]}
    f.update(zip(SKILLS, w[4:12]))
    return f


def write_levels_txt(path):
    with open(path, 'w') as f:
        f.write('# New Year Lemmings 1992: level settings. Edit the numbers, then run "modkit.py build".\n'
                '# Limits: release_rate 1-99, lemmings 1-100, to_save 0-lemmings, minutes 1-9, skills 0-99.\n'
                '# title: up to 31 characters.\n'
                '# Level 5 is in the game files but may not be reachable in the game.\n')
        for k in range(NUM_LEVELS):
            fl = level_fields(k)
            f.write(f'\n[level {k + 1}]\n')
            for key, v in fl.items():
                f.write(f'{key:13s}= {v}\n')


def parse_levels_txt(path):
    levels, cur = {}, None
    for ln, line in enumerate(open(path), 1):
        s = line.strip()
        if not s or s.startswith('#'):
            continue
        if s.startswith('[') and s.endswith(']'):
            parts = s[1:-1].split()
            if len(parts) != 2 or parts[0] != 'level' or not parts[1].isdigit() or not 1 <= int(parts[1]) <= NUM_LEVELS:
                die(f'levels.txt line {ln}: expected [level 1] .. [level {NUM_LEVELS}]')
            cur = levels.setdefault(int(parts[1]) - 1, {})
            continue
        if '=' not in s or cur is None:
            die(f'levels.txt line {ln}: expected "name = value" inside a [level N] section')
        key, val = (x.strip() for x in s.split('=', 1))
        if key == 'title':
            if len(val) > 31:
                die(f'levels.txt line {ln}: title is longer than 31 characters')
            cur[key] = val
        elif key in LIMITS:
            if not val.isdigit():
                die(f'levels.txt line {ln}: {key} must be a whole number')
            lo, hi = LIMITS[key]
            if not lo <= int(val) <= hi:
                die(f'levels.txt line {ln}: {key} must be between {lo} and {hi}')
            cur[key] = int(val)
        else:
            die(f'levels.txt line {ln}: unknown setting "{key}"')
    for k, fl in levels.items():
        if 'to_save' in fl and 'lemmings' in fl and fl['to_save'] > fl['lemmings']:
            die(f'level {k + 1}: to_save ({fl["to_save"]}) is more than lemmings ({fl["lemmings"]})')
    return levels


# ---------------------------------------------------------------- banner text
BANNER_LEN, BANNER_SPACE = 40, 0x801B - 0x7D87 + 1     # 660 bytes of messages + end marker
BANNER_CHARS = set(' ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?\'&/^-:()%')


def parse_banner_txt(path):
    slots = {}
    for ln, line in enumerate(open(path, encoding='utf-8'), 1):
        s = line.strip()
        if not s or s.startswith('#'):
            continue
        key, sep, val = s.partition('=')
        key, val = key.strip(), val.strip()
        if not sep or not key.isdigit() or int(key) != len(slots) + 1:
            die(f'banner.txt line {ln}: expected "{len(slots) + 1} = text" (messages numbered 1, 2, 3... in order)')
        if len(val) > BANNER_LEN:
            die(f'banner.txt line {ln}: message is {len(val)} characters, the limit is {BANNER_LEN}')
        bad = sorted(set(val) - BANNER_CHARS)
        if bad:
            die(f'banner.txt line {ln}: characters the banner font may not have: {"".join(bad)!r}')
        slots[int(key)] = val
    size = sum(4 + (BANNER_LEN - len(t)) // 2 + len(t) for t in slots.values()) + 1
    if size > BANNER_SPACE:
        die(f'banner.txt: the messages need {size} bytes, the game has room for {BANNER_SPACE}')
    return slots


# ---------------------------------------------------------------- commands
def read(path):
    if not os.path.exists(path):
        die(f'{path} not found (unpack the disk first: python3 tools/unpack_disk.py)')
    return open(path, 'rb').read()


def extract():
    os.makedirs(os.path.join(MOD, 'art'), exist_ok=True)
    lv = os.path.join(MOD, 'levels.txt')
    if os.path.exists(lv):
        print(f'kept existing {os.path.relpath(lv, ROOT)} (delete it to export again)')
    else:
        write_levels_txt(lv)
        print(f'wrote {os.path.relpath(lv, ROOT)}')
    for name, what in PICTURES.items():
        pic = Ilbm(read(os.path.join(DATA, name)))
        path = os.path.join(MOD, 'art', name + '.png')
        if os.path.exists(path):
            print(f'kept existing {os.path.relpath(path, ROOT)}')
            continue
        png_write(path, pic.w, pic.h, pic.pixels(), pic.pal[:1 << pic.np])
        print(f'wrote {os.path.relpath(path, ROOT)}  ({pic.w}x{pic.h}, {1 << pic.np} colours) - {what}')


def build():
    read(os.path.join(DATA, 'loader.bin'))
    if os.path.exists(OUT):
        shutil.rmtree(OUT)
    shutil.copytree(DATA, OUT)
    changes = []

    # levels
    lv = os.path.join(MOD, 'levels.txt')
    if os.path.exists(lv):
        for k, new in sorted(parse_levels_txt(lv).items()):
            old = level_fields(k)
            merged = {**old, **new}
            if merged == old:
                continue
            d = bytearray(read(level_path(DATA, k)))
            d[:24] = struct.pack('>12H', merged['release_rate'], merged['lemmings'], merged['to_save'],
                                 merged['minutes'], *[merged[s] for s in SKILLS])
            d[0x7E0:0x800] = (' ' + merged['title']).ljust(32).encode('latin1')
            open(level_path(OUT, k), 'wb').write(d)
            diff = ', '.join(f'{key} {old[key]}->{merged[key]}' for key in merged if merged[key] != old[key])
            changes.append(f'level {k + 1}: {diff}')

    # pictures
    for name in PICTURES:
        path = os.path.join(MOD, 'art', name + '.png')
        if not os.path.exists(path):
            continue
        pic = Ilbm(read(os.path.join(DATA, name)))
        w, h, rows = png_read(path)
        if (w, h) != (pic.w, pic.h):
            die(f'{name}.png is {w}x{h}, it must stay {pic.w}x{pic.h}')
        pal = pic.pal[:1 << pic.np]
        lookup = {c: i for i, c in reversed(list(enumerate(pal)))}
        px, off_palette = bytearray(w * h), 0
        for y, row in enumerate(rows):
            for x, c in enumerate(row):
                i = lookup.get(c)
                if i is None:
                    off_palette += 1
                    i = min(range(len(pal)), key=lambda j: sum((a - b) ** 2 for a, b in zip(pal[j], c)))
                    lookup[c] = i
                px[y * w + x] = i
        if px == pic.pixels():
            continue
        new, spare = pic.with_pixels(px)
        if new is None:
            die(f'{name}.png: the edited picture packs {spare} bytes bigger than the space it has. '
                f'Large flat areas pack small; fine detail, noise and dithering pack large.')
        open(os.path.join(OUT, name), 'wb').write(new)
        note = f'{name}: picture changed, {spare} bytes of space to spare'
        if off_palette:
            note += (f'; {off_palette} pixels used colours outside the picture\'s palette and were '
                     f'matched to the nearest palette colour')
        changes.append(note)

    # menu banner
    bn = os.path.join(MOD, 'banner.txt')
    if os.path.exists(bn):
        slots = parse_banner_txt(bn)
        if slots:
            with open(os.path.join(OUT, 'banner.txt'), 'w') as f:
                for k, t in sorted(slots.items()):
                    f.write(f'{k} = {t}\n')
            size = sum(4 + (BANNER_LEN - len(t)) // 2 + len(t) for t in slots.values()) + 1
            changes.append(f'banner: {len(slots)} messages, {size} of {BANNER_SPACE} bytes')

    for c in changes or ['no changes: the files are identical to the originals']:
        print(' - ' + c)
    print(f'wrote {os.path.relpath(OUT, ROOT)}  (play it: ./build/newyear_lemmings --data {os.path.relpath(OUT, ROOT)})')


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'extract':
        extract()
    elif cmd == 'build':
        build()
    else:
        sys.exit(__doc__)
