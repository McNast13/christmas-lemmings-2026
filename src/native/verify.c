/* Verification build: every recompiled block is re-run on Musashi from the same starting
 * state, fed the same memory read values, and its registers and memory writes are compared.
 * Development only. */
#include "rt.h"
#include "m68k.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t write, size; uint32_t addr, val; } Acc;

#define LOG_MAX 65536
static Acc acc[LOG_MAX];
static int nacc, rpos;
static bool active, aborted, replaying, mismatch;
static uint32_t st_D[8], st_A[8], st_sr, st_usp, st_ssp, st_pc;
static char why[256];

static uint64_t blocks_checked, blocks_skipped, mismatches;
static int reports;

static void log_acc(int w, int sz, uint32_t a, uint32_t v)
{
    if (!active || aborted) return;
    if (nacc >= LOG_MAX) { aborted = true; return; }
    acc[nacc++] = (Acc){ (uint8_t)w, (uint8_t)sz, a & 0xFFFFFF, v };
}

/* real accesses (same as the inline versions in rt.h) plus logging */
uint32_t rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    uint32_t v = a < 0x200000 ? chipram[a & CHIP_MASK] : rt_io_read8(a);
    log_acc(0, 1, a, v);
    return v;
}
uint32_t rd16(uint32_t a)
{
    a &= 0xFFFFFF;
    uint32_t v = a < 0x200000 ? chip_r16(a) : rt_io_read16(a);
    log_acc(0, 2, a, v);
    return v;
}
uint32_t rd32(uint32_t a)
{
    a &= 0xFFFFFF;
    uint32_t v = a < 0x1FFFFD ? ((uint32_t)chip_r16(a) << 16 | chip_r16(a + 2)) : rt_io_read32(a);
    log_acc(0, 4, a, v);
    return v;
}
void wr8(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF; v &= 0xFF;
    log_acc(1, 1, a, v);
    if (a < 0x200000) chipram[a & CHIP_MASK] = (uint8_t)v; else rt_io_write8(a, v);
}
void wr16(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF; v &= 0xFFFF;
    log_acc(1, 2, a, v);
    if (a < 0x200000) chip_w16(a, (uint16_t)v); else rt_io_write16(a, v);
}
void wr32(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    log_acc(1, 4, a, v);
    if (a < 0x1FFFFD) { chip_w16(a, (uint16_t)(v >> 16)); chip_w16(a + 2, (uint16_t)v); }
    else rt_io_write32(a, v);
}

/* ---- Musashi side: reads come from the log, writes are checked against it ---- */
static uint32_t replay_read(int sz, uint32_t a)
{
    a &= 0xFFFFFF;
    if (mismatch) return 0;
    if (rpos >= nacc || acc[rpos].write || acc[rpos].size != sz || acc[rpos].addr != a) {
        snprintf(why, sizeof why, "Musashi read%d %06x, recompiled did %s", sz * 8, a,
                 rpos >= nacc ? "nothing more" : acc[rpos].write ? "a write" : "a different read");
        if (rpos < nacc) snprintf(why + strlen(why), sizeof why - strlen(why), " (%s%d %06x = %x)",
                                  acc[rpos].write ? "write" : "read", acc[rpos].size * 8, acc[rpos].addr, acc[rpos].val);
        mismatch = true;
        return 0;
    }
    return acc[rpos++].val;
}
static bool pd_pending;           /* Musashi split a -(An) long write: low word seen, high word due */
static void replay_write(int sz, uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    v &= sz == 1 ? 0xFF : sz == 2 ? 0xFFFF : 0xFFFFFFFF;
    if (mismatch) return;
    /* Musashi writes move.l/movem.l -(An) as low word at a+2 then high word at a; the
     * recompiled code does one long write with the same result in memory */
    if (sz == 2 && rpos < nacc && acc[rpos].write && acc[rpos].size == 4) {
        if (!pd_pending && acc[rpos].addr + 2 == a && (acc[rpos].val & 0xFFFF) == v) { pd_pending = true; return; }
        if (pd_pending && acc[rpos].addr == a && (acc[rpos].val >> 16) == v) { pd_pending = false; rpos++; return; }
    }
    if (rpos >= nacc || !acc[rpos].write || acc[rpos].size != sz || acc[rpos].addr != a || acc[rpos].val != v) {
        snprintf(why, sizeof why, "Musashi write%d %06x = %x, recompiled did ", sz * 8, a, v);
        if (rpos >= nacc) strcat(why, "nothing more");
        else snprintf(why + strlen(why), sizeof why - strlen(why), "%s%d %06x = %x",
                      acc[rpos].write ? "write" : "read", acc[rpos].size * 8, acc[rpos].addr, acc[rpos].val);
        mismatch = true;
        return;
    }
    rpos++;
}

unsigned int m68k_read_memory_8(unsigned int a)  { return replay_read(1, a); }
unsigned int m68k_read_memory_16(unsigned int a) { return replay_read(2, a); }
unsigned int m68k_read_memory_32(unsigned int a) { return replay_read(4, a); }
unsigned int m68k_read_pcrelative_8(unsigned int a)  { return replay_read(1, a); }
unsigned int m68k_read_pcrelative_16(unsigned int a) { return replay_read(2, a); }
unsigned int m68k_read_pcrelative_32(unsigned int a) { return replay_read(4, a); }
void m68k_write_memory_8(unsigned int a, unsigned int v)  { replay_write(1, a, v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { replay_write(2, a, v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { replay_write(4, a, v); }
/* instruction fetch: straight from memory (code never changes) */
unsigned int m68k_read_immediate_16(unsigned int a)
{
    a &= 0xFFFFFF;
    if (a == 0xEFFFF0) return 0x4E73;
    return a < 0x200000 ? chip_r16(a) : 0;
}
unsigned int m68k_read_immediate_32(unsigned int a) { return m68k_read_immediate_16(a) << 16 | m68k_read_immediate_16(a + 2); }
unsigned int m68k_read_disassembler_8(unsigned int a)  { a &= 0xFFFFFF; return a < 0x200000 ? chipram[a & CHIP_MASK] : 0; }
unsigned int m68k_read_disassembler_16(unsigned int a) { return m68k_read_immediate_16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_immediate_32(a); }

static void report(uint32_t end_pc, uint32_t at_pc, const char *what)
{
    mismatches++;
    if (reports >= 40) return;
    reports++;
    char dis[128];
    m68k_disassemble(dis, at_pc, M68K_CPU_TYPE_68000);
    fprintf(stderr, "VERIFY MISMATCH block %06x->%06x at %06x [%s]: %s\n", st_pc, end_pc, at_pc, dis, what);
}

static void replay(uint32_t end_pc, const uint32_t *D, const uint32_t *A, uint32_t sr, uint32_t usp, uint32_t ssp)
{
    static bool inited;
    if (!inited) { m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68000); inited = true; }
    m68k_set_irq(0);
    m68k_set_reg(M68K_REG_SR, st_sr);
    bool sup = st_sr & 0x2000;
    for (int i = 0; i < 8; i++) { m68k_set_reg(M68K_REG_D0 + i, st_D[i]); }
    for (int i = 0; i < 7; i++) { m68k_set_reg(M68K_REG_A0 + i, st_A[i]); }
    if (sup) { m68k_set_reg(M68K_REG_USP, st_usp); m68k_set_reg(M68K_REG_ISP, st_A[7]); m68k_set_reg(M68K_REG_A7, st_A[7]); }
    else { m68k_set_reg(M68K_REG_ISP, st_ssp); m68k_set_reg(M68K_REG_USP, st_A[7]); m68k_set_reg(M68K_REG_A7, st_A[7]); }
    m68k_set_reg(M68K_REG_PC, st_pc);
    rpos = 0;
    mismatch = false;
    pd_pending = false;
    replaying = true;
    uint32_t pc = st_pc, last = st_pc;
    int steps = 0;
    do {
        last = pc;
        m68k_execute(1);
        pc = m68k_get_reg(NULL, M68K_REG_PC) & 0xFFFFFF;
        steps++;
    } while (pc != end_pc && steps < 200000 && !mismatch);
    replaying = false;
    blocks_checked++;
    if (mismatch) { report(end_pc, last, why); return; }
    if (pc != end_pc) { report(end_pc, last, "Musashi never reached the block end"); return; }
    if (rpos != nacc) {
        snprintf(why, sizeof why, "recompiled made %d more accesses (next: %s%d %06x)", nacc - rpos,
                 acc[rpos].write ? "write" : "read", acc[rpos].size * 8, acc[rpos].addr);
        report(end_pc, last, why);
        return;
    }
    char diff[512] = "";
    for (int i = 0; i < 8; i++) {
        uint32_t m = m68k_get_reg(NULL, M68K_REG_D0 + i);
        if (m != D[i]) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " D%d %08x/%08x", i, m, D[i]);
    }
    for (int i = 0; i < 8; i++) {
        uint32_t m = m68k_get_reg(NULL, M68K_REG_A0 + i);
        if (m != A[i]) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " A%d %08x/%08x", i, m, A[i]);
    }
    uint32_t msr = m68k_get_reg(NULL, M68K_REG_SR) & 0xA71F;
    if (msr != (sr & 0xA71F)) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " SR %04x/%04x", msr, sr & 0xA71F);
    bool s = sr & 0x2000;
    uint32_t other_m = s ? m68k_get_reg(NULL, M68K_REG_USP) : m68k_get_reg(NULL, M68K_REG_ISP);
    uint32_t other_r = s ? usp : ssp;
    if (other_m != other_r) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " %s %08x/%08x", s ? "USP" : "SSP", other_m, other_r);
    if (diff[0]) {
        char msg[600];
        snprintf(msg, sizeof msg, "registers differ (Musashi/recompiled):%s", diff);
        report(end_pc, last, msg);
    }
}

void rt_verify_block(uint32_t pc, const uint32_t *D, const uint32_t *A, uint32_t sr, uint32_t usp, uint32_t ssp)
{
    if (active && !aborted && nacc >= 0) replay(pc, D, A, sr, usp, ssp);
    else if (active) blocks_skipped++;
    memcpy(st_D, D, sizeof st_D);
    memcpy(st_A, A, sizeof st_A);
    st_sr = sr; st_usp = usp; st_ssp = ssp; st_pc = pc;
    nacc = 0;
    active = true;
    aborted = false;
}

void rt_verify_abort(void) { aborted = true; }

void rt_verify_summary(void)
{
    fprintf(stderr, "verify: %llu blocks checked, %llu skipped (interrupted), %llu mismatches\n",
            (unsigned long long)blocks_checked, (unsigned long long)blocks_skipped, (unsigned long long)mismatches);
}
