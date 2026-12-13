/* Amiga OCS chip layer — native C reimplementation of the parts New Year Lemmings 1992 uses.
 * Shared by the internal emulator harness (Musashi) and the recompiled native build. */
#ifndef AMIGA_H
#define AMIGA_H

#include <stdint.h>
#include <stdbool.h>

/* ---- memory map ---- */
#define CHIP_SIZE   0x100000u      /* 1 MB chip RAM (matches the FS-UAE reference config) */
#define CHIP_MASK   (CHIP_SIZE - 1)

extern uint8_t chipram[CHIP_SIZE];

uint32_t mem_read8(uint32_t a);
uint32_t mem_read16(uint32_t a);
uint32_t mem_read32(uint32_t a);
void     mem_write8(uint32_t a, uint32_t v);
void     mem_write16(uint32_t a, uint32_t v);
void     mem_write32(uint32_t a, uint32_t v);

static inline uint16_t chip_r16(uint32_t a) { a &= CHIP_MASK & ~1u; return (uint16_t)(chipram[a] << 8 | chipram[a + 1]); }
static inline void chip_w16(uint32_t a, uint16_t v) { a &= CHIP_MASK & ~1u; chipram[a] = v >> 8; chipram[a + 1] = (uint8_t)v; }

/* ---- timing (PAL) ---- */
#define CCK_PER_LINE   227          /* colour clocks per line (227.5 rounded down) */
#define LINES_PER_FRAME 313
#define CPU_PER_CCK    2            /* 7.09 MHz CPU = 2 x 3.546895 MHz colour clock */

/* ---- display canvas (hires resolution, overscan) ---- */
#define CANVAS_W  704               /* lowres 0x71..0x1D1 doubled */
#define CANVAS_H  288               /* lines 0x1C..0x13C */
#define CANVAS_X0 0x71              /* first lowres DIW coordinate on the canvas */
#define CANVAS_Y0 0x1C
extern uint32_t canvas[CANVAS_W * CANVAS_H];   /* 0x00RRGGBB */

/* ---- custom chips ---- */
typedef struct {
    uint16_t dmacon, intena, intreq, adkcon;
    uint32_t cop1lc, cop2lc, coppc;
    bool     cop_waiting;
    uint16_t cop_wait_v, cop_wait_h, cop_mask_v, cop_mask_h;
    bool     copper_danger;
    uint16_t diwstrt, diwstop, ddfstrt, ddfstop;
    uint16_t bplcon0, bplcon1, bplcon2;
    int16_t  bpl1mod, bpl2mod;
    uint32_t bplpt[6];
    uint16_t color[32];
    uint32_t sprpt[8];
    uint16_t sprpos[8], sprctl[8], sprdata[8], sprdatb[8];
    bool     spr_armed[8];
    int      spr_state[8];        /* 0 = fetch control words, 1 = waiting, 2 = displaying, 3 = done */
    /* blitter */
    uint16_t bltcon0, bltcon1, bltafwm, bltalwm;
    uint32_t bltpt[4];            /* A B C D */
    int16_t  bltmod[4];
    uint16_t bltdat[3];           /* A B C holding */
    /* disk */
    uint32_t dskpt;
    uint16_t dsklen, dsklen_prev, dsksync;
    /* audio */
    struct { uint32_t lc; uint16_t len, per, vol, dat; } aud[4];
    /* input */
    uint16_t joy0dat, joy1dat, potgo;
    /* serial (unused) */
    uint16_t serper;
    /* beam */
    int vpos, hpos;
    int frame;
} Custom;

extern Custom cu;

void     custom_reset(void);
uint16_t custom_read(uint32_t reg);
void     custom_write(uint32_t reg, uint16_t v);
void     custom_update_irq(void);
void     custom_raise(uint16_t bits);   /* set INTREQ bits */

/* advance the beam by n colour clocks (runs copper, display, disk, audio) */
void     custom_run(int cck);
bool     custom_frame_done(void);       /* true once after each completed frame */

void     blitter_start(uint16_t bltsize);

/* ---- CIA ---- */
typedef struct {
    uint8_t pra, prb, ddra, ddrb;
    uint16_t ta, tb, ta_latch, tb_latch;
    uint8_t cra, crb;
    uint8_t icr_data, icr_mask;
    uint32_t tod, tod_alarm, tod_latch;
    bool tod_latched, tod_stopped, tod_write_alarm;
    uint8_t sdr;
} CIA;

extern CIA cia_a, cia_b;
void    cia_reset(void);
uint8_t cia_read(CIA *c, int reg);
void    cia_write(CIA *c, int reg, uint8_t v);
void    cia_tick(int eclocks);          /* advance timers */
void    cia_tod_vsync(void);
void    cia_tod_hsync(void);
void    cia_key_event(uint8_t amiga_keycode, bool down);
uint8_t cia_a_pra_inputs(void);

/* ---- game data (plain files; replaces the game's disk routine, see gamedata.c) ---- */
bool    gamedata_load(const char *dir);           /* loads every game file, false if any is missing */
const uint8_t *gamedata_loader(void);             /* the 4 KB second-stage loader (goes to $70000) */
void    gamedata_disk_call(uint32_t *D, const uint32_t *A);  /* one call of the disk routine */
void    gamedata_banner_apply(void);          /* menu banner text from banner.txt, once per frame */

/* ---- audio ---- */
void    paula_reset(void);
void    paula_dma_changed(uint16_t old_dmacon, uint16_t new_dmacon);
void    paula_run(int cck);
int     paula_fetch(int16_t *out_stereo, int frames);  /* pull mixed samples (48 kHz) */

/* ---- input from the host ---- */
void    input_mouse_move(int dx, int dy);
void    input_mouse_buttons(bool left, bool right);

/* ---- CPU interface (implemented by the harness or the recompiled runtime) ---- */
void    cpu_set_irq(int level);

/* ---- diagnostics ---- */
extern int amiga_verbose;
void    amiga_log(const char *fmt, ...);

#endif
