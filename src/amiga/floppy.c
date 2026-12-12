/* DF0: floppy drive + disk DMA. MFM tracks are generated from the ADF (standard AmigaDOS
 * sector format), so the game's own trackloader reads them exactly as from a real disk. */
#include "amiga.h"
#include <string.h>

#define TRACK_BYTES   12668
#define TRACK_WORDS   (TRACK_BYTES / 2)
#define CCK_PER_WORD  113            /* 32 us per MFM word at 500 kbit/s */

static const uint8_t *disk;
static bool inserted;
static int cyl, side;                /* side: 0 = lower head, 1 = upper head */
static bool motor, selected;

static uint8_t track[TRACK_BYTES];
static int track_cached = -1;
static int pos_words;                /* rotational position */
static int pos_frac;
static int dma_delay = -1;           /* cck until DSKBLK */

bool floppy_insert(const uint8_t *adf, uint32_t size)
{
    if (size != 901120) return false;
    disk = adf;
    inserted = true;
    track_cached = -1;
    return true;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }

/* add MFM clock bits to a long holding data bits in the even positions */
static uint32_t clk(uint32_t v, uint32_t *prev_lsb)
{
    uint32_t c = ~((v << 1) | (v >> 1) | (*prev_lsb << 31)) & 0xAAAAAAAAu;
    v |= c;
    *prev_lsb = v & 1;
    return v;
}

static void build_track(int t)
{
    const uint8_t *src = disk + (uint32_t)t * 11 * 512;
    uint8_t *p = track;
    memset(track, 0xAA, sizeof track);
    for (int s = 0; s < 11; s++) {
        uint32_t prev = 0;
        uint32_t raw[2 + 2 + 8 + 2 + 2 + 256];
        int n = 0;
        uint32_t info = 0xFF000000u | (uint32_t)t << 16 | (uint32_t)s << 8 | (uint32_t)(11 - s);
        raw[n++] = (info >> 1) & 0x55555555u;
        raw[n++] = info & 0x55555555u;
        for (int i = 0; i < 8; i++) raw[n++] = 0;       /* sector label: zeros, odd then even */
        uint32_t hsum = 0;
        for (int i = 0; i < 10; i++) hsum ^= raw[i];
        hsum &= 0x55555555u;
        raw[n++] = (hsum >> 1) & 0x55555555u;
        raw[n++] = hsum & 0x55555555u;
        uint32_t dsum = 0;
        uint32_t data[256];
        for (int i = 0; i < 128; i++) {
            const uint8_t *d = src + s * 512 + i * 4;
            uint32_t v = (uint32_t)d[0] << 24 | d[1] << 16 | d[2] << 8 | d[3];
            data[i] = (v >> 1) & 0x55555555u;
            data[i + 128] = v & 0x55555555u;
        }
        for (int i = 0; i < 256; i++) dsum ^= data[i];
        dsum &= 0x55555555u;
        raw[n++] = (dsum >> 1) & 0x55555555u;
        raw[n++] = dsum & 0x55555555u;
        memcpy(&raw[n], data, sizeof data);
        n += 256;

        put32(p, 0xAAAAAAAAu); p += 4;
        put32(p, 0x44894489u); p += 4;
        prev = 1;
        for (int i = 0; i < n; i++) { put32(p, clk(raw[i], &prev)); p += 4; }
    }
    /* gap after the last sector stays 0xAA */
    track_cached = t;
}

static uint16_t track_word(int w)
{
    w %= TRACK_WORDS;
    return (uint16_t)(track[w * 2] << 8 | track[w * 2 + 1]);
}

void floppy_prb_write(uint8_t old, uint8_t now)
{
    bool sel_now = !(now & 0x08);
    bool sel_old = !(old & 0x08);
    if (sel_now && !sel_old) motor = !(now & 0x80);   /* motor latched when DF0 is selected */
    selected = sel_now;
    side = (now & 0x04) ? 0 : 1;
    if (selected && (old & 0x01) && !(now & 0x01)) {
        if (now & 0x02) { if (cyl > 0) cyl--; }
        else { if (cyl < 79) cyl++; }
    }
}

uint8_t floppy_pra_bits(void)
{
    uint8_t v = 0x3C;
    if (!selected) return v;
    if (motor && inserted) v &= ~0x20;    /* RDY */
    if (cyl == 0) v &= ~0x10;             /* TK0 */
    v &= ~0x08;                           /* WPRO: write protected */
    if (!inserted) v &= ~0x04;            /* CHNG */
    return v;
}

void floppy_dma_start(void)
{
    int len = cu.dsklen & 0x3FFF;
    if (!(cu.dmacon & 0x0200) || !(cu.dmacon & 0x0010)) {
        if (amiga_verbose) amiga_log("disk DMA started with DMA disabled (dmacon %04x)", cu.dmacon);
    }
    if (cu.dsklen & 0x4000) {             /* write: ignored, report done */
        amiga_log("disk write ignored (%d words)", len);
        dma_delay = 4 * CCK_PER_LINE;
        return;
    }
    if (!inserted || !motor) { dma_delay = -1; return; }
    int t = cyl * 2 + side;
    if (t != track_cached) build_track(t);
    int w = pos_words;
    if (cu.adkcon & 0x0400) {             /* WORDSYNC */
        int i;
        for (i = 0; i < TRACK_WORDS; i++) if (track_word(w + i) == cu.dsksync) break;
        if (i == TRACK_WORDS) { dma_delay = -1; return; }
        w += i + 1;
        custom_raise(0x1000);             /* DSKSYNC */
    }
    uint32_t dst = cu.dskpt;
    for (int i = 0; i < len; i++) { chip_w16(dst, track_word(w + i)); dst += 2; }
    cu.dskpt = dst;
    if (amiga_verbose) amiga_log("disk read cyl %d side %d: %d words", cyl, side, len);
    pos_words = (w + len) % TRACK_WORDS;
    dma_delay = 2 * CCK_PER_LINE;         /* faster than a real drive */
}

void floppy_run(int cck)
{
    if (motor) {
        pos_frac += cck;
        while (pos_frac >= CCK_PER_WORD) {
            pos_frac -= CCK_PER_WORD;
            if (++pos_words >= TRACK_WORDS) {
                pos_words = 0;
                if (selected) {
                    cia_b.icr_data |= 0x10;     /* index pulse on FLG */
                    if (cia_b.icr_mask & 0x10) custom_raise(0x2000);
                }
            }
        }
    }
    if (dma_delay >= 0) {
        dma_delay -= cck;
        if (dma_delay < 0) custom_raise(0x0002);  /* DSKBLK */
    }
}
