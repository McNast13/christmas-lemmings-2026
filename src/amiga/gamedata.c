/* Game data from plain files instead of a disk image.
 *
 * The game (at $6638) and its boot loader (at $7945C) each carry the same disk routine: called
 * with a command in D1, it drives the floppy hardware directly and returns a status in D0.
 * This file is a native replacement, called in place of those routines (by the recompiled code
 * and by the internal harness). Commands, from the game code and a trace of every call:
 *   0  load file: A0 = name, A1 = destination. D1 = bytes loaded.
 *   1  load level D0 (2048 bytes) to A1. D1 = its disk offset.
 *   2  read the file table (disk 0x400-0x13FF, 4 KB) into the buffer set by command 5.
 *   5  set up: A0 = file table buffer, A1 = track buffer; find a drive (D0 < 0: any), read the table.
 *   6  select drive D0 and read the table.
 * Only D0 and D1 are changed (the original saves D2-D7/A0-A6). The work area at A5 is updated
 * the way the original leaves it: +$4 drive, +$6 table buffer, +$A track buffer, +$E bytes read,
 * +$12 track, +$14 status, +$16 saved INTENA.
 * Files come from the data folder written by tools/unpack_disk.py. */
#include "amiga.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* file table order on the original disk (rebuilt for commands 2/5/6) */
static const char *const file_names[] = {
    "rampic", "Psygnosis", "panel1", "panel2", "endsample", "BasicFX", "FullFX",
    "Ground1", "Objects1", "Ground2", "Objects2", "Ground3", "Objects3", "Ground4", "Objects4",
    "tune1", "tune2", "tune3", "tune4", "tune5", "tune6", "bass3", "bass4", "blaster1", "blaster2",
    "bleep1", "drum2", "highnote", "lead11", "mega", "new2", "new4", "new5", "new6", "new7", "new8",
    "organ2", "Icons", "dmalogo", "loadpic", "Code",
};
#define NFILES (int)(sizeof file_names / sizeof file_names[0])
#define NLEVELS 5
#define LEVEL_SIZE 0x800
#define LOADER_SIZE 0x1000

typedef struct { uint8_t *data; uint32_t size; } Blob;
static Blob files[NFILES], levels[NLEVELS], loader;

static bool load_blob(const char *dir, const char *name, Blob *b, uint32_t want)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "missing game file %s\n", path); return false; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > CHIP_SIZE || (want && (uint32_t)n != want)) {
        fprintf(stderr, "game file %s has the wrong size (%ld bytes)\n", path, n);
        fclose(f);
        return false;
    }
    b->data = malloc((size_t)n);
    b->size = (uint32_t)n;
    bool ok = fread(b->data, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) fprintf(stderr, "cannot read %s\n", path);
    return ok;
}

static void banner_load(const char *dir);

bool gamedata_load(const char *dir)
{
    bool ok = load_blob(dir, "loader.bin", &loader, LOADER_SIZE);
    for (int i = 0; i < NFILES; i++) ok &= load_blob(dir, file_names[i], &files[i], 0);
    for (int i = 0; i < NLEVELS; i++) {
        char name[16];
        snprintf(name, sizeof name, "level%d.lvl", i + 1);
        ok &= load_blob(dir, name, &levels[i], LEVEL_SIZE);
    }
    if (!ok) fprintf(stderr, "game data folder %s is incomplete (create it with tools/unpack_disk.py)\n", dir);
    banner_load(dir);
    return ok;
}

const uint8_t *gamedata_loader(void) { return loader.data; }

static void put(uint32_t addr, const uint8_t *src, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) chipram[(addr + i) & CHIP_MASK] = src[i];
}
static void put16(uint32_t a, uint16_t v) { chip_w16(a & CHIP_MASK, v); }
static void put32(uint32_t a, uint32_t v) { put16(a, (uint16_t)(v >> 16)); put16(a + 2, (uint16_t)v); }

/* disk bytes 0x400-0x13FF: the file table, 0xFF filler, level 1 */
static void write_table(uint32_t addr)
{
    uint8_t t[0x1000];
    memset(t, 0xFF, sizeof t);
    static const uint8_t first[16] = { 'G','A','S','T','O','N','S','P','L','A','T','T', 0x00,0x03,0x2C,0x00 };
    memcpy(t, first, 16);
    for (int i = 0; i < NFILES; i++) {
        uint8_t *e = t + 16 * (i + 1);
        size_t n = strlen(file_names[i]);
        memcpy(e, file_names[i], n);
        if (n < 12) e[n] = 0;
        uint32_t s = files[i].size;
        e[12] = (uint8_t)(s >> 24); e[13] = (uint8_t)(s >> 16); e[14] = (uint8_t)(s >> 8); e[15] = (uint8_t)s;
    }
    memcpy(t + 0x800, levels[0].data, LEVEL_SIZE);
    put(addr, t, sizeof t);
}

static int find_file(uint32_t name_addr)
{
    char name[13];
    for (int i = 0; i < 12; i++) name[i] = (char)chipram[(name_addr + i) & CHIP_MASK];
    name[12] = 0;
    for (int i = 0; i < NFILES; i++) if (!strcmp(name, file_names[i])) return i;
    return -1;
}

void gamedata_disk_call(uint32_t *D, const uint32_t *A)
{
    uint32_t a5 = A[5] & 0xFFFFFF;
    uint32_t cmd = D[1] & 0xFFFF;
    int16_t status = 0;
    put16(a5 + 0x16, cu.intena & 0x7FFF);
    chipram[(a5 + 2) & CHIP_MASK] = 0;
    chipram[(a5 + 3) & CHIP_MASK] = 0;
    put32(a5 + 0x0E, 0);

    switch (cmd) {
    case 0: {                                           /* load file by name */
        int i = find_file(A[0]);
        if (i < 0) { status = -1; D[1] = 0; amiga_log("disk: file not found"); break; }
        put(A[1], files[i].data, files[i].size);
        put32(a5 + 0x0E, files[i].size);
        D[1] = files[i].size;
        break;
    }
    case 1: {                                           /* load level */
        uint32_t n = D[0] & 0xFFFF;
        if (n >= NLEVELS) { status = -1; break; }
        put(A[1], levels[n].data, LEVEL_SIZE);
        put32(a5 + 0x0E, LEVEL_SIZE);
        D[1] = 0xC00 + n * LEVEL_SIZE;
        break;
    }
    case 5:                                             /* set up buffers, then as 6 */
        put32(a5 + 0x06, A[0]);
        put32(a5 + 0x0A, A[1]);
        /* fall through */
    case 6: {                                           /* select drive (D0 < 0: first found) */
        int16_t drive = (int16_t)D[0];
        chipram[(a5 + 4) & CHIP_MASK] = (uint8_t)(drive < 0 ? 3 : drive + 3);
    }   /* fall through */
    case 2: {                                           /* read file table */
        uint32_t buf = (uint32_t)chipram[(a5 + 6) & CHIP_MASK] << 24 | chipram[(a5 + 7) & CHIP_MASK] << 16 |
                       chipram[(a5 + 8) & CHIP_MASK] << 8 | chipram[(a5 + 9) & CHIP_MASK];
        write_table(buf);
        put32(a5 + 0x0E, 0x1000);
        D[1] = (D[1] & 0xFFFF0000u) | 0xFFFF;
        break;
    }
    default:
        amiga_log("disk: unsupported command %u", cmd);
        status = -6;
        break;
    }
    put16(a5 + 0x12, 0);
    put16(a5 + 0x14, (uint16_t)status);
    D[0] = (uint32_t)(int32_t)status;
}

/* Menu banner text (optional banner.txt in the data folder, written by tools/modkit).
 * The menu's scrolling banner is a list of messages inside the packed Code file, unpacked by the
 * game to $7D87-$801A (15 messages) with an end marker $FE at $801B. Each message is: a byte the
 * game sets to $28 / clears (x position), a y byte, the text, 00, FF. The game keeps pointers to
 * the current and next message at $82D2/$82D6 (A5 = $81E6, +$EC/+$F0) and goes back to $7D87 when
 * the next byte is $FE. It repaints the banner background before drawing each message, so only
 * the leading spaces (centring in 40 characters) are needed.
 * banner.txt lines "N = text" (N = 1, 2, 3, ... in order) give the whole list. Once the game has
 * unpacked its own list (all 15 message ends in place), the new list is written over it with its
 * own end marker, and any pointers already into the list are moved to the same message number. */
#define BANNER_ADDR  0x7D87u
#define BANNER_END   0x801Bu              /* original end marker: the space is $7D87-$801A */
#define BANNER_MAX   32
#define BANNER_LEN   40
#define BANNER_PTRS  0x82D2u
static uint8_t banner_list[BANNER_END - BANNER_ADDR + 1];
static uint32_t banner_off[BANNER_MAX];
static int banner_n, banner_size;

static void banner_load(const char *dir)
{
    char path[1024], line[256];
    snprintf(path, sizeof path, "%s/banner.txt", dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    int n = 0, size = 0;
    bool ok = true;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        if (atoi(line) != n + 1 || n == BANNER_MAX) { ok = false; break; }
        char *t = eq + 1;
        while (*t == ' ') t++;
        int len = (int)strcspn(t, "\r\n");
        while (len && t[len - 1] == ' ') len--;
        if (len > BANNER_LEN) len = BANNER_LEN;
        int pad = (BANNER_LEN - len) / 2, need = 2 + pad + len + 2;
        if (size + need + 1 > (int)sizeof banner_list) { ok = false; break; }
        banner_off[n++] = (uint32_t)size;
        uint8_t *p = banner_list + size;
        p[0] = n == 1 ? 0x00 : 0x28;
        p[1] = 0;
        memset(p + 2, ' ', (size_t)pad);
        memcpy(p + 2 + pad, t, (size_t)len);
        p[2 + pad + len] = 0;
        p[3 + pad + len] = 0xFF;
        size += need;
    }
    fclose(f);
    if (!ok || !n) { fprintf(stderr, "%s ignored: messages must be numbered 1, 2, 3... and fit\n", path); return; }
    banner_list[size++] = 0xFE;
    banner_n = n;
    banner_size = size;
}

void gamedata_banner_apply(void)
{
    if (!banner_n) return;
    for (int i = 0; i < 15; i++) {                 /* the game's own list is in place */
        uint32_t s = BANNER_ADDR + (uint32_t)i * 44;
        if (chipram[s + 1] != 0 || chipram[s + 42] != 0 || chipram[s + 43] != 0xFF) return;
    }
    if (chipram[BANNER_END] != 0xFE) return;
    memcpy(&chipram[BANNER_ADDR], banner_list, (size_t)banner_size);
    for (int k = 0; k < 2; k++) {                  /* pointers already set: same message number */
        uint32_t pa = BANNER_PTRS + 4u * (uint32_t)k;
        uint32_t v = (uint32_t)chipram[pa] << 24 | chipram[pa + 1] << 16 | chipram[pa + 2] << 8 | chipram[pa + 3];
        if (v < BANNER_ADDR || v > BANNER_END) continue;
        int idx = (int)((v - BANNER_ADDR) / 44);
        uint32_t nv = idx < banner_n ? BANNER_ADDR + banner_off[idx] : BANNER_ADDR + (uint32_t)banner_size - 1;
        chipram[pa + 1] = (uint8_t)(nv >> 16); chipram[pa + 2] = (uint8_t)(nv >> 8); chipram[pa + 3] = (uint8_t)nv;
    }
}
