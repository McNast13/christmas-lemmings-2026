/* Static recompiler: 68000 machine code -> C.
 *
 *   recomp <code_image.bin> <out.c> <coverage files...>
 *
 * The code image is a 1 MB chip-RAM image holding every code region at its execution address.
 * Coverage files list executed instruction addresses (recorded from play); they seed discovery,
 * which then follows static control flow to find code that was not executed.
 *
 * Output: one C function game_run() containing a switch over every instruction address.
 * Registers live in locals; consecutive instructions fall through; static branches are gotos;
 * dynamic transfers (RTS, RTE, JMP (An), interrupts) go through the switch. Each instruction
 * adds its 68000 cycle cost (Musashi's table) so the chip layer keeps real-time pace. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m68k.h"

extern unsigned char m68ki_cycles[][0x10000];

#define IMG_SIZE 0x100000
static uint8_t img[IMG_SIZE];
static uint8_t is_insn[IMG_SIZE / 2], is_target[IMG_SIZE / 2], queued[IMG_SIZE / 2];
static uint32_t *work;
static int nwork, capwork;

/* Musashi callbacks (disassembler only) */
static unsigned rdimg16(unsigned a) { a &= IMG_SIZE - 1; return (unsigned)(img[a] << 8 | img[(a + 1) & (IMG_SIZE - 1)]); }
unsigned int m68k_read_disassembler_8(unsigned int a) { return img[a & (IMG_SIZE - 1)]; }
unsigned int m68k_read_disassembler_16(unsigned int a) { return rdimg16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return rdimg16(a) << 16 | rdimg16(a + 2); }
unsigned int m68k_read_memory_8(unsigned int a) { return m68k_read_disassembler_8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return rdimg16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return m68k_read_disassembler_32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) {}
void m68k_write_memory_16(unsigned int a, unsigned int v) {}
void m68k_write_memory_32(unsigned int a, unsigned int v) {}
void hl_instr_hook(unsigned int pc) {}

/* ---------------- output buffer ---------------- */
typedef struct {
    char *buf; size_t len, cap;
    bool on;
} Out;
static Out O;
static void emit(const char *fmt, ...)
{
    if (!O.on) return;
    char tmp[4096];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (O.len + n + 1 > O.cap) { O.cap = (O.cap + n + 1) * 2; O.buf = realloc(O.buf, O.cap); }
    memcpy(O.buf + O.len, tmp, n + 1);
    O.len += n;
}

/* ---------------- decode state ---------------- */
typedef struct {
    uint32_t pc;        /* instruction address */
    uint32_t p;         /* read pointer for extension words */
    uint16_t op;
    bool fallthrough;   /* control may continue to the next instruction */
    uint32_t targets[4]; int ntargets;   /* static successors that need labels/checks */
    bool bad;
    int extra_cyc;      /* compile-time cycle extras */
    int tmp;            /* temp var counter */
} D;

static uint16_t w16(D *d) { uint16_t v = (uint16_t)rdimg16(d->p); d->p += 2; return v; }
static uint32_t w32(D *d) { uint32_t v = (uint32_t)rdimg16(d->p) << 16 | rdimg16(d->p + 2); d->p += 4; return v; }
static void add_target(D *d, uint32_t t) { if (d->ntargets < 4) d->targets[d->ntargets++] = t & 0xFFFFFF; }

static const char *szc(int sz) { return sz == 1 ? "8" : sz == 2 ? "16" : "32"; }
static int bits(int sz) { return sz * 8; }
static const char *mask(int sz) { return sz == 1 ? "0xFFu" : sz == 2 ? "0xFFFFu" : "0xFFFFFFFFu"; }

/* operand */
typedef struct {
    int kind;           /* 0 Dn, 1 An, 2 memory, 3 immediate */
    int reg;
    char addr[16];      /* C variable holding the address (memory) */
    uint32_t imm;
} Opnd;

/* Decode an effective address, consuming extension words, emitting address computation
 * (with (An)+ / -(An) side effects) into a fresh variable. */
static bool ea(D *d, int mode, int reg, int sz, Opnd *o)
{
    memset(o, 0, sizeof *o);
    o->reg = reg;
    int inc = (sz == 1 && reg == 7) ? 2 : sz;
    snprintf(o->addr, sizeof o->addr, "ea%d", d->tmp++);
    switch (mode) {
    case 0: o->kind = 0; return true;
    case 1: o->kind = 1; return true;
    case 2: o->kind = 2; emit("uint32_t %s = A[%d]; ", o->addr, reg); return true;
    case 3: o->kind = 2; emit("uint32_t %s = A[%d]; A[%d] += %d; ", o->addr, reg, reg, inc); return true;
    case 4: o->kind = 2; emit("A[%d] -= %d; uint32_t %s = A[%d]; ", reg, inc, o->addr, reg); return true;
    case 5: { int16_t dsp = (int16_t)w16(d); o->kind = 2; emit("uint32_t %s = A[%d] + (uint32_t)%d; ", o->addr, reg, dsp); return true; }
    case 6: {
        uint16_t ext = w16(d);
        int xr = (ext >> 12) & 7; bool xa = ext & 0x8000, xl = ext & 0x0800;
        int8_t dsp = (int8_t)(ext & 0xFF);
        o->kind = 2;
        emit("uint32_t %s = A[%d] + (uint32_t)%d + %s%c[%d]%s; ", o->addr, reg, dsp, xl ? "" : "SEXT16(", xa ? 'A' : 'D', xr, xl ? "" : ")");
        return true;
    }
    case 7:
        switch (reg) {
        case 0: { uint32_t a = (uint32_t)(int32_t)(int16_t)w16(d); o->kind = 2; emit("uint32_t %s = 0x%08Xu; ", o->addr, a); return true; }
        case 1: { uint32_t a = w32(d); o->kind = 2; emit("uint32_t %s = 0x%08Xu; ", o->addr, a); return true; }
        case 2: { uint32_t base = d->p; int16_t dsp = (int16_t)w16(d); o->kind = 2; emit("uint32_t %s = 0x%08Xu; ", o->addr, (uint32_t)(base + dsp)); return true; }
        case 3: {
            uint32_t base = d->p;
            uint16_t ext = w16(d);
            int xr = (ext >> 12) & 7; bool xa = ext & 0x8000, xl = ext & 0x0800;
            int8_t dsp = (int8_t)(ext & 0xFF);
            o->kind = 2;
            emit("uint32_t %s = 0x%08Xu + %s%c[%d]%s; ", o->addr, (uint32_t)(base + dsp), xl ? "" : "SEXT16(", xa ? 'A' : 'D', xr, xl ? "" : ")");
            return true;
        }
        case 4:
            o->kind = 3;
            if (sz == 1) o->imm = w16(d) & 0xFF;
            else if (sz == 2) o->imm = w16(d);
            else o->imm = w32(d);
            return true;
        }
    }
    d->bad = true;
    return false;
}

/* value expression of an operand (already masked to size) */
static const char *rd(D *d, Opnd *o, int sz)
{
    static char bufs[8][96];
    static int bi;
    char *b = bufs[bi++ & 7];
    switch (o->kind) {
    case 0: snprintf(b, 96, "(D[%d] & %s)", o->reg, mask(sz)); break;
    case 1: snprintf(b, 96, "(A[%d] & %s)", o->reg, mask(sz)); break;
    case 2: snprintf(b, 96, "rd%s(%s)", szc(sz), o->addr); break;
    case 3: snprintf(b, 96, "0x%Xu", o->imm); break;
    }
    return b;
}

static void wr(D *d, Opnd *o, int sz, const char *val)
{
    switch (o->kind) {
    case 0:
        if (sz == 4) emit("D[%d] = (%s); ", o->reg, val);
        else emit("D[%d] = (D[%d] & ~%s) | ((%s) & %s); ", o->reg, o->reg, mask(sz), val, mask(sz));
        break;
    case 1: emit("A[%d] = (%s); ", o->reg, val); break;
    case 2: emit("wr%s(%s, %s); ", szc(sz), o->addr, val); break;
    default: d->bad = true;
    }
}

static const char *cond(int cc)
{
    static const char *c[16] = {
        "1", "0", "(!F.c && !F.z)", "(F.c || F.z)", "!F.c", "F.c", "!F.z", "F.z",
        "!F.v", "F.v", "!F.n", "F.n", "(F.n == F.v)", "(F.n != F.v)", "(!F.z && F.n == F.v)", "(F.z || F.n != F.v)" };
    return c[cc & 15];
}

static void jump_static(uint32_t t)
{
    t &= 0xFFFFFF;
    if (t >= 0xF80000) emit("rt_quit(0x%06Xu); ", t);
    else if (t < IMG_SIZE && !(t & 1)) emit("goto L_%06X; ", t);
    else emit("pc = 0x%06Xu; goto dispatch; ", t);
}

#define PRIV(d) emit("if (!srS) { EXC(8, 0x%06Xu); goto dispatch; } ", (d)->pc)

static int size_from2(int s) { return s == 0 ? 1 : s == 1 ? 2 : s == 2 ? 4 : 0; }   /* bits 7-6 */

/* ---------------- instruction decoding / emission ---------------- */
static void gen(D *d)
{
    uint16_t op = d->op = w16(d);
    int top = op >> 12;
    int rx = (op >> 9) & 7, ry = op & 7, mode = (op >> 3) & 7;
    d->fallthrough = true;
    Opnd s, t;

    switch (top) {
    case 0x0: {
        if ((op & 0x0100) && mode == 1) {               /* MOVEP */
            int16_t dsp = (int16_t)w16(d);
            int opm = (op >> 6) & 7;
            emit("uint32_t a = A[%d] + (uint32_t)%d; ", ry, dsp);
            if (opm == 4) emit("D[%d] = (D[%d] & 0xFFFF0000u) | (rd8(a) << 8) | rd8(a + 2); ", rx, rx);
            else if (opm == 5) emit("D[%d] = (rd8(a) << 24) | (rd8(a + 2) << 16) | (rd8(a + 4) << 8) | rd8(a + 6); ", rx);
            else if (opm == 6) emit("wr8(a, D[%d] >> 8); wr8(a + 2, D[%d]); ", rx, rx);
            else emit("wr8(a, D[%d] >> 24); wr8(a + 2, D[%d] >> 16); wr8(a + 4, D[%d] >> 8); wr8(a + 6, D[%d]); ", rx, rx, rx, rx);
            return;
        }
        if (op & 0x0100 || (op & 0x0F00) == 0x0800) {    /* bit ops */
            int kind = (op >> 6) & 3;                    /* 0 btst 1 bchg 2 bclr 3 bset */
            char bitexpr[32];
            if (op & 0x0100) snprintf(bitexpr, sizeof bitexpr, "D[%d]", rx);
            else snprintf(bitexpr, sizeof bitexpr, "0x%Xu", w16(d) & 0xFF);
            if (mode == 0) {
                emit("uint32_t bit = 1u << (%s & 31); F.z = (D[%d] & bit) == 0; ", bitexpr, ry);
                if (kind == 1) emit("D[%d] ^= bit; ", ry);
                if (kind == 2) emit("D[%d] &= ~bit; ", ry);
                if (kind == 3) emit("D[%d] |= bit; ", ry);
            } else {
                if (!ea(d, mode, ry, 1, &t)) return;
                emit("uint32_t bit = 1u << (%s & 7); uint32_t v = %s; F.z = (v & bit) == 0; ", bitexpr, rd(d, &t, 1));
                if (kind == 1) wr(d, &t, 1, "v ^ bit");
                if (kind == 2) wr(d, &t, 1, "v & ~bit");
                if (kind == 3) wr(d, &t, 1, "v | bit");
            }
            return;
        }
        /* immediate ops */
        int which = (op >> 9) & 7;       /* 0 ori 1 andi 2 subi 3 addi 5 eori 6 cmpi */
        int sz = size_from2((op >> 6) & 3);
        if (!sz) { d->bad = true; return; }
        if (mode == 7 && ry == 4) {      /* to CCR / SR */
            uint16_t imm = w16(d);
            const char *o = which == 0 ? "|" : which == 1 ? "&" : which == 5 ? "^" : NULL;
            if (!o) { d->bad = true; return; }
            if (sz == 1) emit("{ uint32_t ccr = SR_OF(F, 0, 0, 0) %s 0x%Xu; CCR_SET(F, ccr); } ", o, imm & 0xFF);
            else {
                PRIV(d);
                emit("SET_SR(SR_OF(F, srT, srS, ipl) %s 0x%Xu); pc = 0x%06Xu; goto do_sync; ", o, imm, d->p);
                d->fallthrough = false;
            }
            return;
        }
        uint32_t imm = sz == 4 ? w32(d) : sz == 2 ? w16(d) : (w16(d) & 0xFF);
        if (!ea(d, mode, ry, sz, &t)) return;
        char iv[16]; snprintf(iv, sizeof iv, "0x%Xu", imm);
        switch (which) {
        case 0: emit("uint32_t r = f_logic(&F, %d, %s | %s); ", bits(sz), rd(d, &t, sz), iv); wr(d, &t, sz, "r"); break;
        case 1: emit("uint32_t r = f_logic(&F, %d, %s & %s); ", bits(sz), rd(d, &t, sz), iv); wr(d, &t, sz, "r"); break;
        case 5: emit("uint32_t r = f_logic(&F, %d, %s ^ %s); ", bits(sz), rd(d, &t, sz), iv); wr(d, &t, sz, "r"); break;
        case 2: emit("uint32_t r = f_sub(&F, %d, %s, %s); ", bits(sz), iv, rd(d, &t, sz)); wr(d, &t, sz, "r"); break;
        case 3: emit("uint32_t r = f_add(&F, %d, %s, %s); ", bits(sz), iv, rd(d, &t, sz)); wr(d, &t, sz, "r"); break;
        case 6: emit("f_cmp(&F, %d, %s, %s); ", bits(sz), iv, rd(d, &t, sz)); break;
        default: d->bad = true;
        }
        return;
    }
    case 0x1: case 0x2: case 0x3: {                       /* MOVE / MOVEA */
        int sz = top == 1 ? 1 : top == 3 ? 2 : 4;
        int dmode = (op >> 6) & 7;
        if (!ea(d, mode, ry, sz, &s)) return;
        emit("uint32_t v = %s; ", rd(d, &s, sz));
        if (dmode == 1) {
            if (sz == 1) { d->bad = true; return; }
            emit("A[%d] = %s; ", rx, sz == 2 ? "SEXT16(v)" : "v");
            return;
        }
        if (!ea(d, dmode, rx, sz, &t)) return;
        emit("f_logic(&F, %d, v); ", bits(sz));
        wr(d, &t, sz, "v");
        return;
    }
    case 0x4: {
        if (op == 0x4E71) return;                                    /* NOP */
        if (op == 0x4E70) { PRIV(d); emit("/* RESET ignored */ "); return; }
        if (op == 0x4E75) { emit("pc = rd32(A[7]); A[7] += 4; goto dispatch; "); d->fallthrough = false; return; }
        if (op == 0x4E73) {                                          /* RTE */
            PRIV(d);
            emit("{ uint32_t nsr = rd16(A[7]); A[7] += 2; pc = rd32(A[7]); A[7] += 4; SET_SR(nsr); } goto do_sync; ");
            d->fallthrough = false; return;
        }
        if (op == 0x4E77) { emit("CCR_SET(F, rd16(A[7])); A[7] += 2; pc = rd32(A[7]); A[7] += 4; goto dispatch; "); d->fallthrough = false; return; }
        if (op == 0x4E76) { emit("if (F.v) { EXC(7, 0x%06Xu); goto dispatch; } ", d->p); return; }
        if (op == 0x4E72) {                                          /* STOP */
            uint16_t imm = w16(d);
            PRIV(d);
            emit("SET_SR(0x%Xu); rt_stop_wait(ipl); pc = 0x%06Xu; goto do_sync; ", imm, d->p);
            d->fallthrough = false; return;
        }
        if (op == 0x4AFC) { emit("EXC(4, 0x%06Xu); goto dispatch; ", d->pc); d->fallthrough = false; return; }
        if ((op & 0xFFF0) == 0x4E40) { emit("EXC(%d, 0x%06Xu); goto dispatch; ", 32 + (op & 15), d->p); d->fallthrough = false; return; }
        if ((op & 0xFFF8) == 0x4E50) {                               /* LINK */
            int16_t dsp = (int16_t)w16(d);
            emit("A[7] -= 4; wr32(A[7], A[%d]); A[%d] = A[7]; A[7] += (uint32_t)%d; ", ry, ry, dsp);
            return;
        }
        if ((op & 0xFFF8) == 0x4E58) { emit("A[7] = A[%d]; A[%d] = rd32(A[7]); A[7] += 4; ", ry, ry); return; }
        if ((op & 0xFFF8) == 0x4E60) { PRIV(d); emit("usp = A[%d]; ", ry); return; }
        if ((op & 0xFFF8) == 0x4E68) { PRIV(d); emit("A[%d] = usp; ", ry); return; }
        if ((op & 0xFFC0) == 0x4E80 || (op & 0xFFC0) == 0x4EC0) {  /* JSR / JMP */
            bool jsr = (op & 0x0040) == 0;
            if (mode == 7 && (ry == 0 || ry == 1 || ry == 2)) {
                uint32_t target;
                if (ry == 0) target = (uint32_t)(int32_t)(int16_t)w16(d);
                else if (ry == 1) target = w32(d);
                else { uint32_t base = d->p; target = base + (int16_t)w16(d); }
                target &= 0xFFFFFF;
                if (jsr) { emit("A[7] -= 4; wr32(A[7], 0x%06Xu); ", d->p); add_target(d, d->p); }
                if (target < IMG_SIZE) add_target(d, target);
                jump_static(target);
            } else {
                if (!ea(d, mode, ry, 4, &t) || t.kind != 2) { d->bad = true; return; }
                if (jsr) { emit("A[7] -= 4; wr32(A[7], 0x%06Xu); ", d->p); add_target(d, d->p); }
                emit("pc = %s; goto dispatch; ", t.addr);
            }
            d->fallthrough = false;
            return;
        }
        if ((op & 0xFFC0) == 0x40C0) {                               /* MOVE from SR */
            if (!ea(d, mode, ry, 2, &t)) return;
            wr(d, &t, 2, "SR_OF(F, srT, srS, ipl)");
            return;
        }
        if ((op & 0xFFC0) == 0x44C0) {                               /* MOVE to CCR */
            if (!ea(d, mode, ry, 2, &s)) return;
            emit("CCR_SET(F, %s); ", rd(d, &s, 2));
            return;
        }
        if ((op & 0xFFC0) == 0x46C0) {                               /* MOVE to SR */
            PRIV(d);
            if (!ea(d, mode, ry, 2, &s)) return;
            emit("SET_SR(%s); pc = 0x%06Xu; goto do_sync; ", rd(d, &s, 2), d->p);
            d->fallthrough = false;
            return;
        }
        if ((op & 0xFFF8) == 0x4840) { emit("D[%d] = (D[%d] >> 16) | (D[%d] << 16); f_logic(&F, 32, D[%d]); ", ry, ry, ry, ry); return; }
        if ((op & 0xFFF8) == 0x4880) { emit("D[%d] = (D[%d] & 0xFFFF0000u) | (SEXT8(D[%d]) & 0xFFFF); f_logic(&F, 16, D[%d]); ", ry, ry, ry, ry); return; }
        if ((op & 0xFFF8) == 0x48C0) { emit("D[%d] = SEXT16(D[%d]); f_logic(&F, 32, D[%d]); ", ry, ry, ry); return; }
        if ((op & 0xFB80) == 0x4880) {                               /* MOVEM */
            bool tomem = !(op & 0x0400);
            int sz = (op & 0x0040) ? 4 : 2;
            uint16_t list = w16(d);
            int count = __builtin_popcount(list);
            d->extra_cyc += count * (sz == 4 ? 8 : 4);
            if (tomem && mode == 4) {
                emit("uint32_t a = A[%d]; ", ry);
                for (int i = 0; i < 16; i++) if (list & (1 << i)) {
                    int r = 15 - i;     /* bit 0 = A7 ... bit 15 = D0 */
                    emit("a -= %d; wr%s(a, %c[%d]); ", sz, szc(sz), r < 8 ? 'D' : 'A', r & 7);
                }
                emit("A[%d] = a; ", ry);
                return;
            }
            if (!ea(d, mode, ry, sz, &t)) return;
            if (t.kind != 2) { d->bad = true; return; }
            if (mode == 3) emit("A[%d] -= %d; ", ry, sz);   /* undo ea()'s single increment */
            emit("uint32_t a = %s; ", t.addr);
            for (int i = 0; i < 16; i++) if (list & (1 << i)) {
                char rn = i < 8 ? 'D' : 'A';
                if (tomem) emit("wr%s(a, %c[%d]); a += %d; ", szc(sz), rn, i & 7, sz);
                else if (sz == 2) emit("%c[%d] = SEXT16(rd16(a)); a += 2; ", rn, i & 7);
                else emit("%c[%d] = rd32(a); a += 4; ", rn, i & 7);
            }
            if (mode == 3) emit("A[%d] = a; ", ry);
            return;
        }
        if ((op & 0xF1C0) == 0x41C0) {                               /* LEA */
            if (!ea(d, mode, ry, 4, &s) || s.kind != 2) { d->bad = true; return; }
            emit("A[%d] = %s; ", rx, s.addr);
            return;
        }
        if ((op & 0xFFC0) == 0x4840) {                               /* PEA */
            if (!ea(d, mode, ry, 4, &s) || s.kind != 2) { d->bad = true; return; }
            emit("A[7] -= 4; wr32(A[7], %s); ", s.addr);
            return;
        }
        if ((op & 0xF1C0) == 0x4180) {                               /* CHK.W */
            if (!ea(d, mode, ry, 2, &s)) return;
            emit("{ int32_t bound = (int16_t)%s, v = (int16_t)D[%d]; F.z = (v & 0xFFFF) == 0; F.v = 0; F.c = 0; "
                 "if (v < 0 || v > bound) { F.n = v < 0; EXC(6, 0x%06Xu); goto dispatch; } } ", rd(d, &s, 2), rx, d->p);
            return;
        }
        if ((op & 0xFFC0) == 0x4AC0) {                               /* TAS */
            if (!ea(d, mode, ry, 1, &t)) return;
            emit("uint32_t v = %s; f_logic(&F, 8, v); ", rd(d, &t, 1));
            wr(d, &t, 1, "v | 0x80");
            return;
        }
        if ((op & 0xFFC0) == 0x4800) {                               /* NBCD */
            if (!ea(d, mode, ry, 1, &t)) return;
            emit("uint32_t r = f_sbcd(&F, %s, 0); ", rd(d, &t, 1));
            wr(d, &t, 1, "r");
            return;
        }
        {
            int sz = size_from2((op >> 6) & 3);
            int sub = (op >> 8) & 15;
            if (sz && (sub == 0 || sub == 2 || sub == 4 || sub == 6 || sub == 0xA)) {
                if (!ea(d, mode, ry, sz, &t)) return;
                switch (sub) {
                case 0x0: emit("uint32_t r = f_subx(&F, %d, %s, 0); ", bits(sz), rd(d, &t, sz)); wr(d, &t, sz, "r"); return;   /* NEGX */
                case 0x2: wr(d, &t, sz, "0"); emit("F.n = 0; F.z = 1; F.v = 0; F.c = 0; "); return;                          /* CLR */
                case 0x4: emit("uint32_t r = f_sub(&F, %d, %s, 0); ", bits(sz), rd(d, &t, sz)); wr(d, &t, sz, "r"); return;     /* NEG */
                case 0x6: emit("uint32_t r = f_logic(&F, %d, ~%s); ", bits(sz), rd(d, &t, sz)); wr(d, &t, sz, "r"); return;     /* NOT */
                case 0xA: emit("f_logic(&F, %d, %s); ", bits(sz), rd(d, &t, sz)); return;                                      /* TST */
                }
            }
        }
        d->bad = true;
        return;
    }
    case 0x5: {
        int sz = size_from2((op >> 6) & 3);
        int cc = (op >> 8) & 15;
        if (!sz) {
            if (mode == 1) {                                         /* DBcc */
                uint32_t base = d->p;
                int16_t dsp = (int16_t)w16(d);
                uint32_t target = (base + dsp) & 0xFFFFFF;
                add_target(d, target);
                emit("if (!%s) { uint32_t c = (D[%d] - 1) & 0xFFFF; D[%d] = (D[%d] & 0xFFFF0000u) | c; if (c != 0xFFFF) { rt_cyc += 2; ", cond(cc), ry, ry, ry);
                jump_static(target);
                emit("} rt_cyc += 4; } ");
                return;
            }
            d->bad = true;      /* Scc is handled by gen_scc() */
            return;
        }
        int q = rx ? rx : 8;
        if (mode == 1) {                                             /* ADDQ/SUBQ to An: whole register, no flags */
            emit("A[%d] %s= %d; ", ry, (op & 0x0100) ? "-" : "+", q);
            return;
        }
        if (!ea(d, mode, ry, sz, &t)) return;
        emit("uint32_t r = f_%s(&F, %d, %d, %s); ", (op & 0x0100) ? "sub" : "add", bits(sz), q, rd(d, &t, sz));
        wr(d, &t, sz, "r");
        return;
    }
    case 0x6: {                                                      /* Bcc / BRA / BSR */
        int cc = (op >> 8) & 15;
        uint32_t base = d->p;
        int32_t dsp = (int8_t)(op & 0xFF);
        bool wide = dsp == 0;
        if (wide) dsp = (int16_t)w16(d);
        uint32_t target = (base + dsp) & 0xFFFFFF;
        add_target(d, target);
        if (cc == 1) {                                               /* BSR */
            emit("A[7] -= 4; wr32(A[7], 0x%06Xu); ", d->p);
            add_target(d, d->p);
            jump_static(target);
            d->fallthrough = false;
        } else if (cc == 0) {
            jump_static(target);
            d->fallthrough = false;
        } else {
            emit("if (%s) { ", cond(cc));
            jump_static(target);
            emit("} rt_cyc -= %d; ", wide ? -2 : 2);   /* not taken: byte -2, word +2 (68000) */
        }
        return;
    }
    case 0x7:                                                        /* MOVEQ */
        if (op & 0x0100) { d->bad = true; return; }
        emit("D[%d] = 0x%Xu; f_logic(&F, 32, D[%d]); ", rx, (uint32_t)(int32_t)(int8_t)(op & 0xFF), rx);
        return;
    case 0x8: case 0xC: {
        int opm = (op >> 6) & 7;
        if (opm == 3 || opm == 7) {                                  /* DIVU/DIVS (8), MULU/MULS (C) */
            bool sgn = opm == 7;
            if (!ea(d, mode, ry, 2, &s)) return;
            if (top == 0xC) {
                d->extra_cyc += 30;
                if (sgn) emit("D[%d] = (uint32_t)((int32_t)(int16_t)D[%d] * (int32_t)(int16_t)%s); ", rx, rx, rd(d, &s, 2));
                else emit("D[%d] = (D[%d] & 0xFFFF) * %s; ", rx, rx, rd(d, &s, 2));
                emit("f_logic(&F, 32, D[%d]); ", rx);
            } else {
                d->extra_cyc += sgn ? 120 : 100;
                if (!sgn)
                    emit("{ uint32_t src = %s; if (!src) { EXC(5, 0x%06Xu); goto dispatch; } uint32_t q = D[%d] / src, r = D[%d] %% src; "
                         "if (q < 0x10000) { F.z = q == 0; F.n = (q >> 15) & 1; F.v = 0; F.c = 0; D[%d] = (q & 0xFFFF) | (r << 16); } else F.v = 1; } ",
                         rd(d, &s, 2), d->p, rx, rx, rx);
                else
                    emit("{ int32_t src = (int16_t)%s; if (!src) { EXC(5, 0x%06Xu); goto dispatch; } "
                         "if (D[%d] == 0x80000000u && src == -1) { F.z = 1; F.n = 0; F.v = 0; F.c = 0; D[%d] = 0; } else { "
                         "int32_t q = (int32_t)D[%d] / src, r = (int32_t)D[%d] %% src; "
                         "if (q == (int16_t)q) { F.z = (q & 0xFFFF) == 0; F.n = ((uint32_t)q >> 15) & 1; F.v = 0; F.c = 0; D[%d] = ((uint32_t)q & 0xFFFF) | ((uint32_t)r << 16); } else F.v = 1; } } ",
                         rd(d, &s, 2), d->p, rx, rx, rx, rx, rx);
            }
            return;
        }
        if ((op & 0x01F0) == 0x0100) {                               /* SBCD / ABCD */
            const char *fn = top == 0x8 ? "f_sbcd" : "f_abcd";
            if (op & 8) emit("A[%d] -= %d; uint32_t sv = rd8(A[%d]); A[%d] -= %d; uint32_t dv = rd8(A[%d]); wr8(A[%d], %s(&F, sv, dv)); ",
                             ry, ry == 7 ? 2 : 1, ry, rx, rx == 7 ? 2 : 1, rx, rx, fn);
            else emit("D[%d] = (D[%d] & ~0xFFu) | %s(&F, D[%d] & 0xFF, D[%d] & 0xFF); ", rx, rx, fn, ry, rx);
            return;
        }
        if (top == 0xC && (op & 0x0100) && (((op >> 3) & 0x1F) == 0x08 || ((op >> 3) & 0x1F) == 0x09 || ((op >> 3) & 0x1F) == 0x11)) {
            int m = (op >> 3) & 0x1F;
            if (m == 0x08) { emit("uint32_t tmp = D[%d]; D[%d] = D[%d]; D[%d] = tmp; ", rx, rx, ry, ry); return; }
            if (m == 0x09) { emit("uint32_t tmp = A[%d]; A[%d] = A[%d]; A[%d] = tmp; ", rx, rx, ry, ry); return; }
            if (m == 0x11) { emit("uint32_t tmp = D[%d]; D[%d] = A[%d]; A[%d] = tmp; ", rx, rx, ry, ry); return; }
        }
        int sz = size_from2(opm & 3);
        bool to_ea = opm & 4;
        const char *fn = top == 0x8 ? "|" : "&";
        if (!ea(d, mode, ry, sz, &s)) return;
        if (!to_ea) {
            emit("uint32_t r = f_logic(&F, %d, (D[%d] & %s) %s %s); ", bits(sz), rx, mask(sz), fn, rd(d, &s, sz));
            Opnd dn = { 0 }; dn.kind = 0; dn.reg = rx;
            wr(d, &dn, sz, "r");
        } else {
            emit("uint32_t r = f_logic(&F, %d, %s %s (D[%d] & %s)); ", bits(sz), rd(d, &s, sz), fn, rx, mask(sz));
            wr(d, &s, sz, "r");
        }
        return;
    }
    case 0x9: case 0xD: {                                            /* SUB/ADD, SUBA/ADDA, SUBX/ADDX */
        const char *fn = top == 0x9 ? "sub" : "add";
        int opm = (op >> 6) & 7;
        if (opm == 3 || opm == 7) {
            int sz = opm == 3 ? 2 : 4;
            if (!ea(d, mode, ry, sz, &s)) return;
            emit("A[%d] %s= %s%s); ", rx, top == 0x9 ? "-" : "+", sz == 2 ? "SEXT16(" : "(", rd(d, &s, sz));
            return;
        }
        int sz = size_from2(opm & 3);
        if ((opm & 4) && (mode == 0 || mode == 1)) {                 /* ADDX/SUBX */
            if (mode == 0) {
                emit("uint32_t r = f_%sx(&F, %d, D[%d], D[%d]); ", fn, bits(sz), ry, rx);
                Opnd dn = { 0 }; dn.reg = rx; wr(d, &dn, sz, "r");
            } else {
                int dy = (sz == 1 && ry == 7) ? 2 : sz, dx = (sz == 1 && rx == 7) ? 2 : sz;
                emit("A[%d] -= %d; uint32_t sv = rd%s(A[%d]); A[%d] -= %d; uint32_t a = A[%d]; uint32_t r = f_%sx(&F, %d, sv, rd%s(a)); wr%s(a, r); ",
                     ry, dy, szc(sz), ry, rx, dx, rx, fn, bits(sz), szc(sz), szc(sz));
            }
            return;
        }
        if (!ea(d, mode, ry, sz, &s)) return;
        if (!(opm & 4)) {
            emit("uint32_t r = f_%s(&F, %d, %s, D[%d]); ", fn, bits(sz), rd(d, &s, sz), rx);
            Opnd dn = { 0 }; dn.reg = rx; wr(d, &dn, sz, "r");
        } else {
            emit("uint32_t r = f_%s(&F, %d, D[%d], %s); ", fn, bits(sz), rx, rd(d, &s, sz));
            wr(d, &s, sz, "r");
        }
        return;
    }
    case 0xB: {                                                      /* CMP / CMPA / CMPM / EOR */
        int opm = (op >> 6) & 7;
        if (opm == 3 || opm == 7) {
            int sz = opm == 3 ? 2 : 4;
            if (!ea(d, mode, ry, sz, &s)) return;
            emit("f_cmp(&F, 32, %s%s), A[%d]); ", sz == 2 ? "SEXT16(" : "(", rd(d, &s, sz), rx);
            return;
        }
        int sz = size_from2(opm & 3);
        if (!(opm & 4)) {
            if (!ea(d, mode, ry, sz, &s)) return;
            emit("f_cmp(&F, %d, %s, D[%d]); ", bits(sz), rd(d, &s, sz), rx);
            return;
        }
        if (mode == 1) {
            int dy = (sz == 1 && ry == 7) ? 2 : sz, dx = (sz == 1 && rx == 7) ? 2 : sz;
            emit("uint32_t sv = rd%s(A[%d]); A[%d] += %d; uint32_t dv = rd%s(A[%d]); A[%d] += %d; f_cmp(&F, %d, sv, dv); ",
                 szc(sz), ry, ry, dy, szc(sz), rx, rx, dx, bits(sz));
            return;
        }
        if (!ea(d, mode, ry, sz, &t)) return;
        emit("uint32_t r = f_logic(&F, %d, %s ^ D[%d]); ", bits(sz), rd(d, &t, sz), rx);
        wr(d, &t, sz, "r");
        return;
    }
    case 0xE: {                                                      /* shifts / rotates */
        static const char *names[4] = { "as", "ls", "rox", "ro" };
        int sz = size_from2((op >> 6) & 3);
        bool left = op & 0x0100;
        if (!sz) {                                                   /* memory, word, by 1 */
            int kind = (op >> 9) & 3;
            if (!ea(d, mode, ry, 2, &t)) return;
            emit("uint32_t r = f_%s%c(&F, 16, %s, 1); ", names[kind], left ? 'l' : 'r', rd(d, &t, 2));
            wr(d, &t, 2, "r");
            return;
        }
        int kind = (op >> 3) & 3;
        char cnt[32];
        if (op & 0x20) { snprintf(cnt, sizeof cnt, "(int)(D[%d] & 63)", rx); emit("rt_cyc += 2 * (D[%d] & 63); ", rx); }
        else { int c = rx ? rx : 8; snprintf(cnt, sizeof cnt, "%d", c); d->extra_cyc += 2 * c; }
        emit("uint32_t r = f_%s%c(&F, %d, D[%d], %s); ", names[kind], left ? 'l' : 'r', bits(sz), ry, cnt);
        Opnd dn = { 0 }; dn.reg = ry; wr(d, &dn, sz, "r");
        return;
    }
    case 0xA: emit("EXC(10, 0x%06Xu); goto dispatch; ", d->pc); d->fallthrough = false; return;
    case 0xF: emit("EXC(11, 0x%06Xu); goto dispatch; ", d->pc); d->fallthrough = false; return;
    }
    d->bad = true;
}

/* Scc needs its own path (value depends on a runtime condition) */
static bool gen_scc(D *d)
{
    uint16_t op = (uint16_t)rdimg16(d->pc);
    if ((op & 0xF0C0) != 0x50C0 || ((op >> 3) & 7) == 1) return false;
    d->p = d->pc + 2;
    d->op = op;
    d->fallthrough = true;
    Opnd t;
    if (!ea(d, (op >> 3) & 7, op & 7, 1, &t)) return true;
    char v[64];
    snprintf(v, sizeof v, "(%s) ? 0xFFu : 0u", cond((op >> 8) & 15));
    wr(d, &t, 1, v);
    return true;
}

static void decode_one(D *d, uint32_t pc)
{
    memset(d, 0, sizeof *d);
    d->pc = pc;
    d->p = pc;
    if (!gen_scc(d)) gen(d);
}

static void push_work(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a >= IMG_SIZE || (a & 1) || queued[a >> 1]) return;
    queued[a >> 1] = 1;
    if (nwork == capwork) { capwork = capwork ? capwork * 2 : 4096; work = realloc(work, capwork * sizeof *work); }
    work[nwork++] = a;
}

static int cmp_u32(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: recomp code_image.bin out.c coverage...\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(img, 1, IMG_SIZE, f) != IMG_SIZE) { fprintf(stderr, "bad image\n"); return 1; }
    fclose(f);
    m68k_init();

    int seeds = 0;
    for (int i = 3; i < argc; i++) {
        FILE *c = fopen(argv[i], "r");
        if (!c) { fprintf(stderr, "cannot open %s\n", argv[i]); return 1; }
        char line[64];
        while (fgets(line, sizeof line, c)) {
            uint32_t a = (uint32_t)strtoul(line, NULL, 16);
            if (a < IMG_SIZE) { push_work(a); seeds++; }
        }
        fclose(c);
    }
    push_work(0x70000);
    is_target[0x70000 >> 1] = 1;

    /* discovery */
    O.on = false;
    int bad = 0, done = 0, tables = 0, table_entries = 0;
    for (;;) {
        for (; done < nwork; done++) {
            D d;
            decode_one(&d, work[done]);
            if (d.bad) { bad++; continue; }
            is_insn[work[done] >> 1] = 1;
            if (d.fallthrough) push_work(d.p);
            for (int k = 0; k < d.ntargets; k++) {
                if (d.targets[k] < IMG_SIZE) { is_target[d.targets[k] >> 1] = 1; push_work(d.targets[k]); }
            }
        }
        /* Jump tables: runs of BRA.W reached through a computed jump, which static flow cannot
         * follow (e.g. the bomber particle plotter's "jmp (A4,D3.w)" into a table at $4080, the
         * music player's entry table at $1561A and its command table after "jmp (2,PC,D1.w)").
         * A table is a run of BRA.W at 4-byte stride starting at (or up to 8 bytes after) an
         * address that discovered code takes with LEA (d16,PC) / LEA abs.l or jumps to with
         * JMP/JSR (d8,PC,Xn). Every entry and its target are added, then discovery continues. */
        int before = nwork;
        for (int i = 0; i < before; i++) {
            uint32_t a = work[i];
            if (!is_insn[a >> 1] || a + 6 > IMG_SIZE) continue;
            unsigned op = rdimg16(a);
            uint32_t ref;
            if ((op & 0xF1FF) == 0x41FA) ref = a + 2 + (uint32_t)(int16_t)rdimg16(a + 2);
            else if ((op & 0xF1FF) == 0x41F9) ref = (rdimg16(a + 2) << 16 | rdimg16(a + 4)) & 0xFFFFFF;
            else if (op == 0x4EFB || op == 0x4EBB) ref = a + 2 + (uint32_t)(int8_t)img[a + 3];
            else continue;
            for (uint32_t s = ref; s <= ref + 8 && s + 8 <= IMG_SIZE; s += 2) {
                if (s & 1) break;
                if (!(img[s] == 0x60 && img[s + 1] == 0 && img[s + 4] == 0x60 && img[s + 5] == 0)) continue;
                int n = 0;
                for (uint32_t e = s; e + 4 <= IMG_SIZE && img[e] == 0x60 && img[e + 1] == 0; e += 4, n++) {
                    uint32_t t = (e + 2 + (uint32_t)(int16_t)rdimg16(e + 2)) & 0xFFFFFF;
                    if (!queued[e >> 1]) { is_target[e >> 1] = 1; push_work(e); table_entries++; }
                    if (t < IMG_SIZE) { is_target[t >> 1] = 1; push_work(t); }
                }
                if (n) tables++;
                break;
            }
        }
        if (nwork == done) break;
    }
    fprintf(stderr, "recomp: jump tables: %d found, %d entries added\n", tables, table_entries);
    qsort(work, nwork, sizeof *work, cmp_u32);
    int ninsn = 0;
    for (int i = 0; i < nwork; i++) if (is_insn[work[i] >> 1]) ninsn++;
    fprintf(stderr, "recomp: %d seed addresses, %d instructions, %d undecodable addresses\n", seeds, ninsn, bad);

    /* emission */
    O.on = true;
    emit("/* Generated by tools/recomp/recomp.c from New Year Lemmings 1992 (Amiga). Do not edit. */\n");
    emit("#include \"rt.h\"\n\n");
    emit("#define CHECK(a) if (rt_cyc >= rt_next_event) { pc = (a); goto do_sync; }\n");
    emit("#define SET_SR(v) do { uint32_t _n = (v), _s = (_n >> 13) & 1; if (_s != srS) { if (_s) { usp = A[7]; A[7] = ssp; } else { ssp = A[7]; A[7] = usp; } srS = _s; } srT = (_n >> 15) & 1; ipl = (_n >> 8) & 7; CCR_SET(F, _n); } while (0)\n");
    emit("#define EXC(vec, ret) do { uint32_t _sr = SR_OF(F, srT, srS, ipl); if (!srS) { usp = A[7]; A[7] = ssp; srS = 1; } srT = 0; A[7] -= 4; wr32(A[7], (ret)); A[7] -= 2; wr16(A[7], _sr); pc = rd32((vec) * 4); rt_cyc += 34; } while (0)\n");
    emit("void game_run(void)\n{\n");
    emit("    uint32_t D[8], A[8], usp, ssp, srS, srT, ipl, pc;\n    Flags F;\n");
    emit("    for (int i = 0; i < 8; i++) { D[i] = rt_cpu.D[i]; A[i] = rt_cpu.A[i]; }\n");
    emit("    srS = (rt_cpu.sr >> 13) & 1; srT = (rt_cpu.sr >> 15) & 1; ipl = (rt_cpu.sr >> 8) & 7; CCR_SET(F, rt_cpu.sr);\n");
    emit("    usp = rt_cpu.usp; ssp = rt_cpu.ssp; pc = rt_cpu.pc;\n");
    emit("    goto dispatch;\n");
    emit("do_sync:\n    rt_sync();\n");
    emit("    { int lvl = rt_irq_level(); if (lvl > (int)ipl || lvl == 7) { EXC(24 + lvl, pc); ipl = (uint32_t)lvl; } }\n");
    emit("dispatch:\n    pc &= 0xFFFFFF;\n    if (rt_cyc >= rt_next_event) goto do_sync;\n");
    emit("    switch (pc) {\n");

    char dis[256];
    uint32_t prev_end = 0xFFFFFFFF;
    for (int i = 0; i < nwork; i++) {
        uint32_t a = work[i];
        if (!is_insn[a >> 1]) continue;
        D d;
        if (a != prev_end && prev_end != 0xFFFFFFFF) {
            /* gap: previous instruction falls through into non-code, or overlapping decode */
            emit("        pc = 0x%06Xu; goto dispatch;\n", prev_end);
        }
        m68k_disassemble(dis, a, M68K_CPU_TYPE_68000);
        for (char *c = dis; *c; c++) if (*c == '*' || *c == '/') *c = '.';
        emit("    case 0x%06X: L_%06X: /* %s */\n", a, a, dis);
        if (is_target[a >> 1]) emit("        CHECK(0x%06Xu);\n", a);
        if (a == 0x0032D0) {
            /* menu set-up, just before the banner's first message is drawn: apply banner.txt
             * (src/amiga/gamedata.c). The game's code is fully unpacked by now. */
            emit("        gamedata_banner_apply();\n");
        }
        if (a == 0x006638 || a == 0x07945C) {
            /* the game's and the boot loader's disk routine: native, serves the game files
             * (src/amiga/gamedata.c), then returns like RTS */
            emit("        { rt_cyc += 100; gamedata_disk_call(D, A); pc = rd32(A[7]); A[7] += 4; goto dispatch; }\n");
            prev_end = 0xFFFFFFFF;
            continue;
        }
        O.on = false;
        decode_one(&d, a);
        O.on = true;
        int cyc = m68ki_cycles[0][d.op] + d.extra_cyc;
        emit("        { rt_cyc += %d; ", cyc);
        decode_one(&d, a);
        emit("}\n");
        prev_end = d.fallthrough ? d.p : 0xFFFFFFFF;
    }
    if (prev_end != 0xFFFFFFFF) emit("        pc = 0x%06Xu; goto dispatch;\n", prev_end);
    emit("    default:\n        if (pc == 0xEFFFF0u) { uint32_t nsr = rd16(A[7]); A[7] += 2; pc = rd32(A[7]); A[7] += 4; SET_SR(nsr); goto do_sync; }  /* unset vector: RTE */\n");
    emit("        if (pc >= 0xF80000) rt_quit(pc);\n        rt_fatal(\"no recompiled code at\", pc);\n");
    emit("    }\n    pc = 0; goto dispatch;\n}\n");

    FILE *of = fopen(argv[2], "w");
    if (!of) { perror(argv[2]); return 1; }
    fwrite(O.buf, 1, O.len, of);
    fclose(of);
    fprintf(stderr, "recomp: wrote %s (%zu bytes)\n", argv[2], O.len);
    return 0;
}
