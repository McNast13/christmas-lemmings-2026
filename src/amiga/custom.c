/* Custom chips (Agnus/Denise/Paula registers): interrupts, beam, Copper, bitplane + sprite
 * display, Blitter. OCS PAL. */
#include "amiga.h"
#include <string.h>

Custom cu;
uint32_t canvas[CANVAS_W * CANVAS_H];
bool potgo_right_down;

static bool frame_done_flag;
static uint16_t bzero_flag = 1;

/* per-line state */
static bool line_latched;
static uint16_t line_palette[32];
static struct { int h; int reg; uint16_t val; } colchg[512];
static int ncolchg;
static uint16_t ln_bplcon0, ln_bplcon1, ln_bplcon2, ln_diwstrt, ln_diwstop, ln_ddfstrt;
static uint16_t ln_planes[6][48];
static int ln_words;
static bool ln_bpl_active;
static bool ln_vwin;            /* line inside the vertical display window */
/* sprites for this line */
static bool ln_spr_on[8];
static uint16_t ln_spr_a[8], ln_spr_b[8], ln_spr_x[8];
static bool ln_spr_attached[8];

static uint32_t cop_time_next;       /* earliest cck (in-line position) the copper may act */

static inline bool dma_on(uint16_t bit) { return (cu.dmacon & 0x0200) && (cu.dmacon & bit); }

void custom_reset(void)
{
    memset(&cu, 0, sizeof cu);
    cu.potgo = 0xFF00;
    memset(canvas, 0, sizeof canvas);
}

/* ---------------- interrupts ---------------- */

void custom_update_irq(void)
{
    int level = 0;
    if (cu.intena & 0x4000) {
        uint16_t act = cu.intena & cu.intreq & 0x3FFF;
        if (act & 0x2000) level = 6;
        else if (act & 0x1800) level = 5;
        else if (act & 0x0780) level = 4;
        else if (act & 0x0070) level = 3;
        else if (act & 0x0008) level = 2;
        else if (act & 0x0007) level = 1;
    }
    cpu_set_irq(level);
}

void custom_raise(uint16_t bits)
{
    cu.intreq |= bits;
    custom_update_irq();
}

static uint16_t setclr(uint16_t old, uint16_t v)
{
    return (v & 0x8000) ? (old | (v & 0x7FFF)) : (old & ~v);
}

/* ---------------- register access ---------------- */

uint16_t custom_read(uint32_t reg)
{
    switch (reg) {
    case 0x002: return (cu.dmacon & 0x03FF) | (cu.dmacon & 0x0400) | (bzero_flag ? 0x2000 : 0);
    case 0x004: return (uint16_t)(((cu.vpos >> 8) & 1) | 0x0000);
    case 0x006: return (uint16_t)(((cu.vpos & 0xFF) << 8) | (cu.hpos & 0xFF));
    case 0x00A: return cu.joy0dat;
    case 0x00C: return cu.joy1dat;
    case 0x00E: return 0x8000;
    case 0x010: return cu.adkcon;
    case 0x012: case 0x014: return 0;
    case 0x016: return (uint16_t)(0xFF00 & ~(potgo_right_down ? 0x0400 : 0));
    case 0x018: return 0x3000;
    case 0x01A: return 0;
    case 0x01C: return cu.intena;
    case 0x01E: return cu.intreq;
    case 0x000: return 0;
    case 0x088: cu.coppc = cu.cop1lc; cu.cop_waiting = false; return 0;   /* strobes also fire on read (clr.w) */
    case 0x08A: cu.coppc = cu.cop2lc; cu.cop_waiting = false; return 0;
    }
    if (amiga_verbose) amiga_log("read of write-only custom reg %03x", reg);
    return 0xFFFF;
}

static void log_color(int idx, uint16_t v)
{
    v &= 0x0FFF;
    if (cu.color[idx] == v) return;
    cu.color[idx] = v;
    if (ncolchg < 512) {
        colchg[ncolchg].h = cu.hpos;
        colchg[ncolchg].reg = idx;
        colchg[ncolchg].val = v;
        ncolchg++;
    }
}

static inline void setw_hi(uint32_t *p, uint16_t v) { *p = (*p & 0x0000FFFF) | ((uint32_t)(v & 0x1F) << 16); }
static inline void setw_lo(uint32_t *p, uint16_t v) { *p = (*p & 0xFFFF0000) | (v & 0xFFFE); }

void custom_write(uint32_t reg, uint16_t v)
{
    if (reg >= 0x180 && reg < 0x1C0) { log_color((reg - 0x180) >> 1, v); return; }
    if (reg >= 0x0A0 && reg < 0x0E0) {
        int ch = (reg - 0xA0) >> 4;
        if (amiga_verbose >= 2) amiga_log("aud%d reg %x = %04x", ch, reg & 0xF, v);
        switch (reg & 0xF) {
        case 0x0: cu.aud[ch].lc = (cu.aud[ch].lc & 0xFFFF) | ((uint32_t)(v & 0x1F) << 16); break;
        case 0x2: cu.aud[ch].lc = (cu.aud[ch].lc & 0xFFFF0000) | (v & 0xFFFE); break;
        case 0x4: cu.aud[ch].len = v; break;
        case 0x6: cu.aud[ch].per = v; break;
        case 0x8: cu.aud[ch].vol = v & 0x7F; break;
        case 0xA: cu.aud[ch].dat = v; break;
        }
        return;
    }
    if (reg >= 0x0E0 && reg < 0x0F8) {
        int p = (reg - 0xE0) >> 2;
        if (reg & 2) setw_lo(&cu.bplpt[p], v); else setw_hi(&cu.bplpt[p], v);
        return;
    }
    if (reg >= 0x120 && reg < 0x140) {
        int s = (reg - 0x120) >> 2;
        if (reg & 2) setw_lo(&cu.sprpt[s], v); else setw_hi(&cu.sprpt[s], v);
        return;
    }
    if (reg >= 0x140 && reg < 0x180) {
        int s = (reg - 0x140) >> 3;
        switch (reg & 7) {
        case 0: cu.sprpos[s] = v; break;
        case 2: cu.sprctl[s] = v; cu.spr_armed[s] = false; break;
        case 4: cu.sprdata[s] = v; cu.spr_armed[s] = true; break;
        case 6: cu.sprdatb[s] = v; break;
        }
        return;
    }
    switch (reg) {
    case 0x020: setw_hi(&cu.dskpt, v); break;
    case 0x022: setw_lo(&cu.dskpt, v); break;
    case 0x024:
        if ((v & 0x8000) && (cu.dsklen_prev & 0x8000)) { cu.dsklen = v; floppy_dma_start(); }
        cu.dsklen = v;
        cu.dsklen_prev = v;
        break;
    case 0x02A: break;
    case 0x02E: cu.copper_danger = v & 2; break;
    case 0x032: cu.serper = v; break;
    case 0x034: cu.potgo = v; break;
    case 0x036: cu.joy0dat = cu.joy1dat = v & 0xFCFC; break;
    case 0x040: cu.bltcon0 = v; break;
    case 0x042: cu.bltcon1 = v; break;
    case 0x044: cu.bltafwm = v; break;
    case 0x046: cu.bltalwm = v; break;
    case 0x048: setw_hi(&cu.bltpt[2], v); break;
    case 0x04A: setw_lo(&cu.bltpt[2], v); break;
    case 0x04C: setw_hi(&cu.bltpt[1], v); break;
    case 0x04E: setw_lo(&cu.bltpt[1], v); break;
    case 0x050: setw_hi(&cu.bltpt[0], v); break;
    case 0x052: setw_lo(&cu.bltpt[0], v); break;
    case 0x054: setw_hi(&cu.bltpt[3], v); break;
    case 0x056: setw_lo(&cu.bltpt[3], v); break;
    case 0x058: blitter_start(v); break;
    case 0x060: cu.bltmod[2] = (int16_t)(v & 0xFFFE); break;
    case 0x062: cu.bltmod[1] = (int16_t)(v & 0xFFFE); break;
    case 0x064: cu.bltmod[0] = (int16_t)(v & 0xFFFE); break;
    case 0x066: cu.bltmod[3] = (int16_t)(v & 0xFFFE); break;
    case 0x070: cu.bltdat[2] = v; break;
    case 0x072: cu.bltdat[1] = v; break;
    case 0x074: cu.bltdat[0] = v; break;
    case 0x07E: cu.dsksync = v; break;
    case 0x080: setw_hi(&cu.cop1lc, v); break;
    case 0x082: setw_lo(&cu.cop1lc, v); break;
    case 0x084: setw_hi(&cu.cop2lc, v); break;
    case 0x086: setw_lo(&cu.cop2lc, v); break;
    case 0x088: cu.coppc = cu.cop1lc; cu.cop_waiting = false; break;
    case 0x08A: cu.coppc = cu.cop2lc; cu.cop_waiting = false; break;
    case 0x08E: cu.diwstrt = v; break;
    case 0x090: cu.diwstop = v; break;
    case 0x092: cu.ddfstrt = v & 0xFC; break;
    case 0x094: cu.ddfstop = v & 0xFC; break;
    case 0x096: {
        uint16_t old = cu.dmacon;
        cu.dmacon = setclr(cu.dmacon, v) & 0x07FF;
        paula_dma_changed(old, cu.dmacon);
        break;
    }
    case 0x098: break;
    case 0x09A: cu.intena = setclr(cu.intena, v) & 0x7FFF; custom_update_irq(); break;
    case 0x09C:
        cu.intreq = setclr(cu.intreq, v) & 0x7FFF;
        /* CIA interrupt lines are level triggered */
        if ((cia_a.icr_data & cia_a.icr_mask)) cu.intreq |= 0x0008;
        if ((cia_b.icr_data & cia_b.icr_mask)) cu.intreq |= 0x2000;
        custom_update_irq();
        break;
    case 0x09E: cu.adkcon = setclr(cu.adkcon, v) & 0x7FFF; break;
    case 0x100: cu.bplcon0 = v; break;
    case 0x102: cu.bplcon1 = v; break;
    case 0x104: cu.bplcon2 = v; break;
    case 0x108: cu.bpl1mod = (int16_t)(v & 0xFFFE); break;
    case 0x10A: cu.bpl2mod = (int16_t)(v & 0xFFFE); break;
    default:
        if (amiga_verbose) amiga_log("write custom %03x = %04x (ignored)", reg, v);
        break;
    }
}

/* ---------------- input ---------------- */

void input_mouse_move(int dx, int dy)
{
    uint8_t x = (uint8_t)(cu.joy0dat & 0xFF), y = (uint8_t)(cu.joy0dat >> 8);
    x = (uint8_t)(x + dx);
    y = (uint8_t)(y + dy);
    cu.joy0dat = (uint16_t)(y << 8 | x);
}

/* ---------------- Copper ---------------- */

static bool copper_wait_done(void)
{
    int beam = ((cu.vpos & 0xFF) << 8) | (cu.hpos & 0xFE);
    int mask = ((cu.cop_mask_v | 0x80) << 8) | (cu.cop_mask_h & 0xFE);
    int want = (cu.cop_wait_v << 8) | cu.cop_wait_h;
    return (beam & mask) >= (want & mask);
}

static void copper_step(void)
{
    if (!dma_on(0x0080)) return;
    if ((uint32_t)cu.hpos < cop_time_next) return;
    if (cu.cop_waiting) {
        if (!copper_wait_done()) return;
        cu.cop_waiting = false;
        cop_time_next = cu.hpos + 2;
        return;
    }
    uint16_t w1 = chip_r16(cu.coppc), w2 = chip_r16(cu.coppc + 2);
    cu.coppc += 4;
    if (!(w1 & 1)) {
        uint16_t reg = w1 & 0x1FE;
        if (reg < 0x40 && !(reg >= 0x20 && cu.copper_danger)) {
            if (amiga_verbose) amiga_log("copper halted by write to %03x", reg);
            cu.cop_waiting = true;
            cu.cop_wait_v = 0xFF; cu.cop_wait_h = 0xFE; cu.cop_mask_v = 0x7F; cu.cop_mask_h = 0xFE;
            return;
        }
        custom_write(reg, w2);
        cop_time_next = cu.hpos + 4;
    } else {
        cu.cop_wait_v = w1 >> 8;
        cu.cop_wait_h = w1 & 0xFE;
        cu.cop_mask_v = (w2 >> 8) & 0x7F;
        cu.cop_mask_h = w2 & 0xFE;
        if (w2 & 1) {                    /* SKIP */
            if (copper_wait_done()) cu.coppc += 4;
            cop_time_next = cu.hpos + 4;
        } else {
            cu.cop_waiting = true;
            cop_time_next = cu.hpos + 4;
        }
    }
}

/* ---------------- display ---------------- */

static int diw_vstart(uint16_t s) { return s >> 8; }
static int diw_vstop(uint16_t s) { int v = s >> 8; if (!(v & 0x80)) v |= 0x100; return v; }

static void sprites_line(void)
{
    for (int s = 0; s < 8; s++) ln_spr_on[s] = false;
    if (!dma_on(0x0020)) {
        /* manual sprites (CPU-written SPRxDATA) */
        for (int s = 0; s < 8; s++) if (cu.spr_armed[s]) {
            ln_spr_on[s] = true;
            ln_spr_a[s] = cu.sprdata[s]; ln_spr_b[s] = cu.sprdatb[s];
            ln_spr_x[s] = (uint16_t)(((cu.sprpos[s] & 0xFF) << 1) | (cu.sprctl[s] & 1));
            ln_spr_attached[s] = cu.sprctl[s] & 0x80;
        }
        return;
    }
    if (cu.vpos < 0x18) return;
    for (int s = 0; s < 8; s++) {
        int vstart = (cu.sprpos[s] >> 8) | ((cu.sprctl[s] & 4) << 6);
        int vstop = (cu.sprctl[s] >> 8) | ((cu.sprctl[s] & 2) << 7);
        if (amiga_verbose >= 3 && cu.spr_state[s] != 3)
            amiga_log("spr%d state %d pt %06x pos %04x ctl %04x vs %d ve %d", s, cu.spr_state[s], cu.sprpt[s], cu.sprpos[s], cu.sprctl[s], vstart, vstop);
        if (cu.spr_state[s] == 0) {
            uint16_t pos = chip_r16(cu.sprpt[s]), ctl = chip_r16(cu.sprpt[s] + 2);
            cu.sprpt[s] += 4;
            cu.sprpos[s] = pos; cu.sprctl[s] = ctl;
            cu.spr_state[s] = (pos == 0 && ctl == 0) ? 3 : 1;
            continue;
        }
        if (cu.spr_state[s] == 1 && cu.vpos == vstart) cu.spr_state[s] = 2;
        if (cu.spr_state[s] == 2) {
            if (cu.vpos == vstop) {
                /* fetch the next control words on the stop line */
                uint16_t pos = chip_r16(cu.sprpt[s]), ctl = chip_r16(cu.sprpt[s] + 2);
                cu.sprpt[s] += 4;
                cu.sprpos[s] = pos; cu.sprctl[s] = ctl;
                int nvs = (pos >> 8) | ((ctl & 4) << 6);
                cu.spr_state[s] = (pos == 0 && ctl == 0) ? 3 : (nvs == cu.vpos ? 2 : 1);
                if (cu.spr_state[s] != 2) continue;
            }
            uint16_t a = chip_r16(cu.sprpt[s]), b = chip_r16(cu.sprpt[s] + 2);
            cu.sprpt[s] += 4;
            ln_spr_on[s] = true;
            ln_spr_a[s] = a; ln_spr_b[s] = b;
            ln_spr_x[s] = (uint16_t)(((cu.sprpos[s] & 0xFF) << 1) | (cu.sprctl[s] & 1));
            ln_spr_attached[s] = cu.sprctl[s] & 0x80;
        }
    }
}

static void latch_line(void)
{
    line_latched = true;
    ln_bplcon0 = cu.bplcon0; ln_bplcon1 = cu.bplcon1; ln_bplcon2 = cu.bplcon2;
    ln_diwstrt = cu.diwstrt; ln_diwstop = cu.diwstop; ln_ddfstrt = cu.ddfstrt;
    sprites_line();
    int v = cu.vpos;
    ln_vwin = v >= diw_vstart(cu.diwstrt) && v < diw_vstop(cu.diwstop);
    ln_bpl_active = dma_on(0x0100) && ln_vwin;
    ln_words = 0;
    if (!ln_bpl_active) return;
    int nplanes = (cu.bplcon0 >> 12) & 7;
    if (nplanes > 6) nplanes = 6;
    bool hires = cu.bplcon0 & 0x8000;
    int span = (int)cu.ddfstop - (int)cu.ddfstrt;
    if (span < 0) span = 0;
    int words = (span / 8 + 1) * (hires ? 2 : 1);
    if (words > 48) words = 48;
    ln_words = words;
    for (int p = 0; p < nplanes; p++) {
        for (int i = 0; i < words; i++) { ln_planes[p][i] = chip_r16(cu.bplpt[p]); cu.bplpt[p] += 2; }
        cu.bplpt[p] += (p & 1) ? cu.bpl2mod : cu.bpl1mod;
    }
}

static uint32_t rgb12(uint16_t c)
{
    uint32_t r = (c >> 8) & 15, g = (c >> 4) & 15, b = c & 15;
    return (r * 17) << 16 | (g * 17) << 8 | (b * 17);
}

static void render_line(void)
{
    int row = cu.vpos - CANVAS_Y0;
    if (row < 0 || row >= CANVAS_H) return;
    uint32_t *out = &canvas[row * CANVAS_W];

    static uint8_t idx[CANVAS_W];
    static uint8_t spr[CANVAS_W];      /* sprite colour (0 = none), bit 7: pair number follows */
    static uint8_t sprpair[CANVAS_W];
    memset(idx, 0, sizeof idx);
    memset(spr, 0, sizeof spr);

    int nplanes = (ln_bplcon0 >> 12) & 7;
    if (nplanes > 6) nplanes = 6;
    bool hires = ln_bplcon0 & 0x8000;
    bool dpf = ln_bplcon0 & 0x0400;
    bool ham = (ln_bplcon0 & 0x0800) && !hires && nplanes >= 5;

    if (ln_bpl_active && ln_words) {
        int start_lowres = hires ? ln_ddfstrt * 2 + 9 : ln_ddfstrt * 2 + 17;
        for (int p = 0; p < nplanes; p++) {
            int delay = (p & 1) ? ((ln_bplcon1 >> 4) & 15) : (ln_bplcon1 & 15);
            int x = (start_lowres + delay - CANVAS_X0) * 2;
            int step = hires ? 1 : 2;
            for (int i = 0; i < ln_words; i++) {
                uint16_t w = ln_planes[p][i];
                for (int b = 15; b >= 0; b--) {
                    if ((w >> b) & 1) {
                        for (int k = 0; k < step; k++) {
                            int xx = x + k;
                            if (xx >= 0 && xx < CANVAS_W) idx[xx] |= (uint8_t)(1 << p);
                        }
                    }
                    x += step;
                }
            }
        }
    }

    /* sprites (lowres resolution) */
    for (int s = 7; s >= 0; s--) {
        if (!ln_spr_on[s]) continue;
        if ((s & 1) && ln_spr_attached[s]) continue;    /* drawn with its even partner */
        bool att = !(s & 1) && ln_spr_attached[s + 1] && ln_spr_on[s + 1];
        int x0 = (ln_spr_x[s] + 1 - CANVAS_X0) * 2;
        for (int b = 0; b < 16; b++) {
            int bit = 15 - b;
            int c = ((ln_spr_a[s] >> bit) & 1) | (((ln_spr_b[s] >> bit) & 1) << 1);
            int colour;
            if (att) {
                int c2 = ((ln_spr_a[s + 1] >> bit) & 1) | (((ln_spr_b[s + 1] >> bit) & 1) << 1);
                int v = c | (c2 << 2);
                if (!v) continue;
                colour = 16 + v;
            } else {
                if (!c) continue;
                colour = 16 + (s >> 1) * 4 + c;
            }
            for (int k = 0; k < 2; k++) {
                int xx = x0 + b * 2 + k;
                if (xx >= 0 && xx < CANVAS_W) { spr[xx] = (uint8_t)colour; sprpair[xx] = (uint8_t)(s >> 1); }
            }
        }
    }

    /* compose */
    int hstart = (ln_diwstrt & 0xFF);
    int hstop = (ln_diwstop & 0xFF) | 0x100;
    int pf1p = ln_bplcon2 & 7, pf2p = (ln_bplcon2 >> 3) & 7;
    bool pf2pri = ln_bplcon2 & 0x40;
    uint16_t pal[32];
    memcpy(pal, line_palette, sizeof pal);
    int ci = 0;
    uint16_t ham_prev = pal[0];
    for (int xx = 0; xx < CANVAS_W; xx++) {
        int lowres_x = CANVAS_X0 + xx / 2;
        while (ci < ncolchg && colchg[ci].h * 2 + 1 <= lowres_x) { pal[colchg[ci].reg] = colchg[ci].val; ci++; }
        bool inwin = ln_bpl_active && lowres_x >= hstart && lowres_x < hstop;
        uint16_t c12;
        int pfprio = 8;     /* priority code of the visible playfield pixel (8 = none) */
        if (!inwin) {
            c12 = pal[0];
        } else if (dpf) {
            int p1 = (idx[xx] & 1) | ((idx[xx] >> 1) & 2) | ((idx[xx] >> 2) & 4);
            int p2 = ((idx[xx] >> 1) & 1) | ((idx[xx] >> 2) & 2) | ((idx[xx] >> 3) & 4);
            if (p2 && (pf2pri || !p1)) { c12 = pal[8 + p2]; pfprio = pf2p; }
            else if (p1) { c12 = pal[p1]; pfprio = pf1p; }
            else c12 = pal[0];
        } else if (ham) {
            int v = idx[xx];
            int ctl = (v >> 4) & 3, d = v & 15;
            if (ctl == 0) ham_prev = pal[d];
            else if (ctl == 1) ham_prev = (uint16_t)((ham_prev & 0xFF0) | d);
            else if (ctl == 2) ham_prev = (uint16_t)((ham_prev & 0x0FF) | (d << 8));
            else ham_prev = (uint16_t)((ham_prev & 0xF0F) | (d << 4));
            c12 = ham_prev;
            if (v) pfprio = pf2p;
        } else {
            int v = idx[xx];
            if (v >= 32) c12 = (uint16_t)((pal[v - 32] >> 1) & 0x777);
            else c12 = pal[v & 31];
            if (v) pfprio = pf2p;
        }
        if (spr[xx] && ln_vwin && lowres_x >= hstart && lowres_x < hstop) {  /* OCS: no sprites in the border */
            if (sprpair[xx] < pfprio) c12 = pal[spr[xx]];
        }
        out[xx] = rgb12(c12);
    }
}

static void line_start(void)
{
    if (cu.vpos == 0) {
        custom_raise(0x0020);                    /* VERTB */
        cia_tod_vsync();
        cu.coppc = cu.cop1lc;
        cu.cop_waiting = false;
        for (int s = 0; s < 8; s++) cu.spr_state[s] = 0;
    }
    cia_tod_hsync();
    memcpy(line_palette, cu.color, sizeof line_palette);
    ncolchg = 0;
    line_latched = false;
    cop_time_next = 0;
}

void custom_run(int cck)
{
    static int eclock_frac;
    int total = cck;
    while (cck-- > 0) {
        if (cu.hpos == 0) line_start();
        copper_step();
        if (!line_latched) {
            int latch_at = cu.ddfstrt < 0x18 ? 0x18 : cu.ddfstrt;
            if (cu.hpos >= latch_at || cu.hpos >= 0xD8) latch_line();
        }
        cu.hpos++;
        if (cu.hpos >= CCK_PER_LINE) {
            if (!line_latched) latch_line();
            render_line();
            cu.hpos = 0;
            if (++cu.vpos >= LINES_PER_FRAME) {
                cu.vpos = 0;
                cu.frame++;
                frame_done_flag = true;
            }
        }
    }
    floppy_run(total);
    paula_run(total);
    eclock_frac += total;               /* E clock = colour clock / 5 */
    if (eclock_frac >= 5) {
        cia_tick(eclock_frac / 5);
        eclock_frac %= 5;
    }
}

bool custom_frame_done(void)
{
    bool f = frame_done_flag;
    frame_done_flag = false;
    return f;
}

/* ---------------- Blitter ---------------- */

static inline uint16_t minterm(uint8_t lf, uint16_t a, uint16_t b, uint16_t c)
{
    uint16_t d = 0;
    if (lf & 0x80) d |= a & b & c;
    if (lf & 0x40) d |= a & b & ~c;
    if (lf & 0x20) d |= a & ~b & c;
    if (lf & 0x10) d |= a & ~b & ~c;
    if (lf & 0x08) d |= ~a & b & c;
    if (lf & 0x04) d |= ~a & b & ~c;
    if (lf & 0x02) d |= ~a & ~b & c;
    if (lf & 0x01) d |= ~a & ~b & ~c;
    return d;
}

static void blit_line(int len)
{
    uint8_t lf = cu.bltcon0 & 0xFF;
    int ash = cu.bltcon0 >> 12;
    int16_t err = (int16_t)(cu.bltpt[0] & 0xFFFF);
    bool sign = cu.bltcon1 & 0x40;
    bool sing = cu.bltcon1 & 0x02;
    uint16_t texture = cu.bltdat[1];
    int bsh = cu.bltcon1 >> 12;
    texture = (uint16_t)((texture >> bsh) | (texture << (16 - bsh)));
    uint32_t cpt = cu.bltpt[2], dpt = cu.bltpt[3];
    bool onedot = false;
    uint16_t allzero = 0;
    for (int i = 0; i < len; i++) {
        uint16_t a = (uint16_t)(0x8000 >> ash);
        uint16_t b = (texture & 0x8000) ? 0xFFFF : 0;
        uint16_t c = chip_r16(cpt);
        uint16_t d = minterm(lf, a, b, c);
        if (sing && onedot) d = c;
        onedot = true;
        allzero |= d;
        chip_w16(dpt, d);
        dpt = cpt;
        texture = (uint16_t)((texture << 1) | (texture >> 15));
        /* step */
        if (!sign) {
            err = (int16_t)(err + cu.bltmod[0]);
            if (cu.bltcon1 & 0x10) {
                if (cu.bltcon1 & 0x08) { cpt -= cu.bltmod[2]; onedot = false; } else { cpt += cu.bltmod[2]; onedot = false; }
            } else {
                if (cu.bltcon1 & 0x08) { if (ash-- == 0) { ash = 15; cpt -= 2; } }
                else { if (++ash == 16) { ash = 0; cpt += 2; } }
            }
        } else {
            err = (int16_t)(err + cu.bltmod[1]);
        }
        if (cu.bltcon1 & 0x10) {
            if (cu.bltcon1 & 0x04) { if (ash-- == 0) { ash = 15; cpt -= 2; } }
            else { if (++ash == 16) { ash = 0; cpt += 2; } }
        } else {
            if (cu.bltcon1 & 0x04) { cpt -= cu.bltmod[2]; onedot = false; } else { cpt += cu.bltmod[2]; onedot = false; }
        }
        sign = err < 0;
    }
    cu.bltpt[0] = (cu.bltpt[0] & 0xFFFF0000) | (uint16_t)err;
    cu.bltpt[2] = cpt;
    cu.bltpt[3] = dpt;
    cu.bltcon0 = (uint16_t)((cu.bltcon0 & 0x0FFF) | (ash << 12));
    bzero_flag = allzero == 0;
}

void blitter_start(uint16_t bltsize)
{
    int h = bltsize >> 6, w = bltsize & 0x3F;
    if (!h) h = 1024;
    if (!w) w = 64;
    if (amiga_verbose > 1)
        amiga_log("blit con0 %04x con1 %04x %dx%d A %06x B %06x C %06x D %06x", cu.bltcon0, cu.bltcon1, w, h,
                  cu.bltpt[0], cu.bltpt[1], cu.bltpt[2], cu.bltpt[3]);
    if (cu.bltcon1 & 1) {
        blit_line(h);
        custom_raise(0x0040);
        return;
    }
    bool usea = cu.bltcon0 & 0x0800, useb = cu.bltcon0 & 0x0400, usec = cu.bltcon0 & 0x0200, used = cu.bltcon0 & 0x0100;
    uint8_t lf = cu.bltcon0 & 0xFF;
    int ash = cu.bltcon0 >> 12, bsh = cu.bltcon1 >> 12;
    bool desc = cu.bltcon1 & 0x02;
    bool ife = cu.bltcon1 & 0x08, efe = cu.bltcon1 & 0x10, fci = cu.bltcon1 & 0x04;
    int inc = desc ? -2 : 2;
    uint16_t preva = 0, prevb = 0;
    uint16_t anyset = 0;
    for (int y = 0; y < h; y++) {
        bool fc = fci;
        for (int x = 0; x < w; x++) {
            uint16_t a = cu.bltdat[0], b = cu.bltdat[1], c = cu.bltdat[2];
            if (usea) { a = chip_r16(cu.bltpt[0]); cu.bltpt[0] += inc; cu.bltdat[0] = a; }
            if (useb) { b = chip_r16(cu.bltpt[1]); cu.bltpt[1] += inc; cu.bltdat[1] = b; }
            if (usec) { c = chip_r16(cu.bltpt[2]); cu.bltpt[2] += inc; cu.bltdat[2] = c; }
            uint16_t am = a;
            if (x == 0) am &= cu.bltafwm;
            if (x == w - 1) am &= cu.bltalwm;
            uint16_t as, bs;
            if (!desc) {
                as = (uint16_t)((((uint32_t)preva << 16) | am) >> ash);
                bs = (uint16_t)((((uint32_t)prevb << 16) | b) >> bsh);
            } else {
                as = (uint16_t)((((uint32_t)am << 16) | preva) >> (16 - ash));
                bs = (uint16_t)((((uint32_t)b << 16) | prevb) >> (16 - bsh));
            }
            preva = am;
            prevb = b;
            uint16_t d = minterm(lf, as, bs, c);
            if (ife || efe) {
                uint16_t out = 0;
                for (int i = 0; i < 16; i++) {
                    int bit = (d >> i) & 1;
                    if (efe) { if (bit) fc = !fc; if (fc) out |= (uint16_t)(1 << i); }
                    else { if (fc || bit) out |= (uint16_t)(1 << i); if (bit) fc = !fc; }
                }
                d = out;
            }
            anyset |= d;
            if (used) { chip_w16(cu.bltpt[3], d); cu.bltpt[3] += inc; }
        }
        if (desc) {
            if (usea) cu.bltpt[0] -= cu.bltmod[0];
            if (useb) cu.bltpt[1] -= cu.bltmod[1];
            if (usec) cu.bltpt[2] -= cu.bltmod[2];
            if (used) cu.bltpt[3] -= cu.bltmod[3];
        } else {
            if (usea) cu.bltpt[0] += cu.bltmod[0];
            if (useb) cu.bltpt[1] += cu.bltmod[1];
            if (usec) cu.bltpt[2] += cu.bltmod[2];
            if (used) cu.bltpt[3] += cu.bltmod[3];
        }
    }
    bzero_flag = anyset == 0;
    custom_raise(0x0040);
}
