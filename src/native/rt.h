/* Runtime support for the statically recompiled 68000 code.
 * The generated function keeps CPU registers in locals: D[8], A[8], flags F, SR system bits. */
#ifndef RT_H
#define RT_H

#include "amiga.h"
#include <stdint.h>

/* ---- timing ---- */
extern uint64_t rt_cyc;              /* CPU cycles executed so far */
extern uint64_t rt_next_event;       /* rt_sync must run when rt_cyc reaches this */
void rt_sync(void);                  /* advance the chip layer to rt_cyc, run host frame work */
void rt_catch_up(void);              /* advance the chip layer before an I/O access */
int  rt_irq_level(void);             /* pending interrupt level (0 = none) */
void rt_quit(uint32_t from_pc);      /* game jumped into ROM: QUIT */
void rt_fatal(const char *what, uint32_t pc);
void rt_stop_wait(uint32_t ipl);     /* STOP: run the chips until an interrupt above ipl is pending */

/* verification hooks (no-ops unless built with RT_VERIFY) */
#ifdef RT_VERIFY
void rt_verify_abort(void);
void rt_verify_summary(void);
void rt_verify_block(uint32_t pc, const uint32_t *D, const uint32_t *A, uint32_t sr, uint32_t usp, uint32_t ssp);
#endif

/* ---- memory ---- */
uint32_t rt_io_read8(uint32_t a);
uint32_t rt_io_read16(uint32_t a);
uint32_t rt_io_read32(uint32_t a);
void rt_io_write8(uint32_t a, uint32_t v);
void rt_io_write16(uint32_t a, uint32_t v);
void rt_io_write32(uint32_t a, uint32_t v);

#ifdef RT_VERIFY
uint32_t rd8(uint32_t a); uint32_t rd16(uint32_t a); uint32_t rd32(uint32_t a);
void wr8(uint32_t a, uint32_t v); void wr16(uint32_t a, uint32_t v); void wr32(uint32_t a, uint32_t v);
#else
static inline uint32_t rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    return a < 0x200000 ? chipram[a & CHIP_MASK] : rt_io_read8(a);
}
static inline uint32_t rd16(uint32_t a)
{
    a &= 0xFFFFFF;
    return a < 0x200000 ? chip_r16(a) : rt_io_read16(a);
}
static inline uint32_t rd32(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < 0x1FFFFD) return (uint32_t)chip_r16(a) << 16 | chip_r16(a + 2);
    return rt_io_read32(a);
}
static inline void wr8(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    if (a < 0x200000) chipram[a & CHIP_MASK] = (uint8_t)v; else rt_io_write8(a, v);
}
static inline void wr16(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    if (a < 0x200000) chip_w16(a, (uint16_t)v); else rt_io_write16(a, v);
}
static inline void wr32(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    if (a < 0x1FFFFD) { chip_w16(a, (uint16_t)(v >> 16)); chip_w16(a + 2, (uint16_t)v); }
    else rt_io_write32(a, v);
}
#endif

/* ---- flags ---- */
typedef struct { uint32_t x, n, z, v, c; } Flags;

#define MSK(b) ((uint32_t)((1ull << (b)) - 1))
#define SGN(b, v) (((v) >> ((b) - 1)) & 1)
#define SEXT8(v)  ((uint32_t)(int32_t)(int8_t)(v))
#define SEXT16(v) ((uint32_t)(int32_t)(int16_t)(v))

static inline uint32_t f_logic(Flags *F, int b, uint32_t r)
{
    r &= MSK(b);
    F->n = SGN(b, r); F->z = r == 0; F->v = 0; F->c = 0;
    return r;
}
static inline uint32_t f_add(Flags *F, int b, uint32_t s, uint32_t d)
{
    s &= MSK(b); d &= MSK(b);
    uint64_t t = (uint64_t)s + d;
    uint32_t r = (uint32_t)t & MSK(b);
    F->x = F->c = (uint32_t)(t >> b) & 1;
    F->v = SGN(b, (s ^ r) & (d ^ r));
    F->n = SGN(b, r); F->z = r == 0;
    return r;
}
static inline uint32_t f_sub(Flags *F, int b, uint32_t s, uint32_t d)   /* d - s */
{
    s &= MSK(b); d &= MSK(b);
    uint64_t t = (uint64_t)d - s;
    uint32_t r = (uint32_t)t & MSK(b);
    F->x = F->c = (uint32_t)(t >> b) & 1;
    F->v = SGN(b, (s ^ d) & (r ^ d));
    F->n = SGN(b, r); F->z = r == 0;
    return r;
}
static inline void f_cmp(Flags *F, int b, uint32_t s, uint32_t d)
{
    uint32_t x = F->x;
    f_sub(F, b, s, d);
    F->x = x;
}
static inline uint32_t f_addx(Flags *F, int b, uint32_t s, uint32_t d)
{
    s &= MSK(b); d &= MSK(b);
    uint64_t t = (uint64_t)s + d + F->x;
    uint32_t r = (uint32_t)t & MSK(b);
    F->x = F->c = (uint32_t)(t >> b) & 1;
    F->v = SGN(b, (s ^ r) & (d ^ r));
    F->n = SGN(b, r);
    if (r) F->z = 0;
    return r;
}
static inline uint32_t f_subx(Flags *F, int b, uint32_t s, uint32_t d)
{
    s &= MSK(b); d &= MSK(b);
    uint64_t t = (uint64_t)d - s - F->x;
    uint32_t r = (uint32_t)t & MSK(b);
    F->x = F->c = (uint32_t)(t >> b) & 1;
    F->v = SGN(b, (s ^ d) & (r ^ d));
    F->n = SGN(b, r);
    if (r) F->z = 0;
    return r;
}

/* shifts and rotates (count already reduced as the 68000 does: immediate 1-8, register mod 64) */
static inline uint32_t f_asl(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    if (!cnt) { F->c = 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0; return v; }
    uint32_t vflag = 0, c = 0;
    for (int i = 0; i < cnt; i++) {
        c = SGN(b, v);
        v = (v << 1) & MSK(b);
        if (SGN(b, v) != c) vflag = 1;
    }
    F->x = F->c = c; F->v = vflag; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_asr(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    if (!cnt) { F->c = 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0; return v; }
    uint32_t sign = SGN(b, v), c = 0;
    for (int i = 0; i < cnt; i++) {
        c = v & 1;
        v = (v >> 1) | (sign << (b - 1));
    }
    F->x = F->c = c; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_lsl(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    if (!cnt) { F->c = 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0; return v; }
    uint32_t c = 0;
    for (int i = 0; i < cnt; i++) { c = SGN(b, v); v = (v << 1) & MSK(b); }
    F->x = F->c = c; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_lsr(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    if (!cnt) { F->c = 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0; return v; }
    uint32_t c = 0;
    for (int i = 0; i < cnt; i++) { c = v & 1; v >>= 1; }
    F->x = F->c = c; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_rol(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    uint32_t c = 0;
    for (int i = 0; i < cnt; i++) { c = SGN(b, v); v = ((v << 1) | c) & MSK(b); }
    F->c = cnt ? c : 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_ror(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    uint32_t c = 0;
    for (int i = 0; i < cnt; i++) { c = v & 1; v = (v >> 1) | (c << (b - 1)); }
    F->c = cnt ? c : 0; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_roxl(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    for (int i = 0; i < cnt; i++) { uint32_t c = SGN(b, v); v = ((v << 1) | F->x) & MSK(b); F->x = c; }
    F->c = F->x; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}
static inline uint32_t f_roxr(Flags *F, int b, uint32_t v, int cnt)
{
    v &= MSK(b);
    for (int i = 0; i < cnt; i++) { uint32_t c = v & 1; v = (v >> 1) | (F->x << (b - 1)); F->x = c; }
    F->c = F->x; F->v = 0; F->n = SGN(b, v); F->z = v == 0;
    return v;
}

/* BCD (as Musashi implements them) */
static inline uint32_t f_abcd(Flags *F, uint32_t s, uint32_t d)
{
    uint32_t res = (s & 0x0F) + (d & 0x0F) + F->x;
    F->v = ~res;
    if (res > 9) res += 6;
    res += (s & 0xF0) + (d & 0xF0);
    F->x = F->c = res > 0x99;
    if (F->c) res -= 0xA0;
    F->v &= res;
    F->v = (F->v >> 7) & 1;
    F->n = (res >> 7) & 1;
    res &= 0xFF;
    if (res) F->z = 0;
    return res;
}
static inline uint32_t f_sbcd(Flags *F, uint32_t s, uint32_t d)
{
    uint32_t res = (d & 0x0F) - (s & 0x0F) - F->x;
    F->v = ~res;
    if (res > 9) res -= 6;
    res += (d & 0xF0) - (s & 0xF0);
    F->x = F->c = res > 0x99;
    if (F->c) res += 0xA0;
    res &= 0xFF;
    F->v &= res;
    F->v = (F->v >> 7) & 1;
    F->n = (res >> 7) & 1;
    if (res) F->z = 0;
    return res;
}

#define SR_OF(F, srT, srS, ipl) ((uint32_t)((srT) << 15 | (srS) << 13 | (ipl) << 8 | (F).x << 4 | (F).n << 3 | (F).z << 2 | (F).v << 1 | (F).c))
#define CCR_SET(F, val) do { uint32_t _v = (val); (F).x = (_v >> 4) & 1; (F).n = (_v >> 3) & 1; (F).z = (_v >> 2) & 1; (F).v = (_v >> 1) & 1; (F).c = _v & 1; } while (0)

/* CPU state exchanged with the runtime (start-up, verification) */
typedef struct {
    uint32_t D[8], A[8];
    uint32_t pc, sr, usp, ssp;
} CpuState;
extern CpuState rt_cpu;

void game_run(void);   /* generated */

#endif
