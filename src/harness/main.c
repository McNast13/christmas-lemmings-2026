/* Internal emulator harness: Musashi 68000 + the native chip layer.
 * Development tool only (reference + code capture); never shipped.
 *
 *   lemmings_harness [--data dir] [--headless] [--frames N] [--shot-every N] [--shot-prefix p]
 *                    [--coverage file] [--verbose N] [--click f:x:y ...]
 */
#include "../amiga/amiga.h"
#include "m68k.h"
#include "../frontend/frontend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- Musashi glue ---------------- */
unsigned int m68k_read_memory_8(unsigned int a)  { return mem_read8(a); }
#define STUB_ADDR 0xEFFFF0           /* RTE stub for vectors the game never set: outside RAM so the game can't overwrite it */
unsigned int m68k_read_memory_16(unsigned int a) { return (a & 0xFFFFFF) == STUB_ADDR ? 0x4E73 : mem_read16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return mem_read32(a); }
static uint8_t *coverage;            /* 1 bit per even address in the 16 MB space */
static unsigned last_pc;
static int smc_reports;
static inline bool executed(unsigned a) { a &= 0xFFFFFE; return coverage && (coverage[a >> 4] & (1 << ((a >> 1) & 7))); }
static void smc_check(unsigned a, int n)
{
    if (!coverage) return;
    for (int i = 0; i < n; i += 2) if (executed(a + i) && smc_reports < 200) {
        smc_reports++;
        amiga_log("SMC: write to executed code %06x from pc %06x", (a + i) & 0xFFFFFF, last_pc);
    }
}
void m68k_write_memory_8(unsigned int a, unsigned int v)  { smc_check(a & ~1u, 1); mem_write8(a, v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { smc_check(a, 2); mem_write16(a, v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { smc_check(a, 4); mem_write32(a, v); }
unsigned int m68k_read_disassembler_8(unsigned int a)  { return mem_read8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return mem_read16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return mem_read32(a); }

void cpu_set_irq(int level) { m68k_set_irq((unsigned)level); }

int coverage_from_frame;
static bool quit_requested;

/* code-consistency check: remember the first opcode word seen at each executed chip address */
static uint16_t *seen_op;
static uint8_t *seen_flag;
static int code_change_reports;

/* --trace-disk: log every call into the game's disk routine ($6638) and the boot loader's copy
 * ($7945C): command, arguments, file name, and the D0/D1 it returns */
static bool trace_disk;
static struct { bool on; uint32_t ret, sp, d1; } dcall;
static void trace_disk_hook(unsigned pc)
{
    if (pc == 0x6638 || pc == 0x7945C) {
        uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0), sp = m68k_get_reg(NULL, M68K_REG_A7);
        char name[16] = "";
        for (int i = 0; i < 12; i++) { uint8_t c = chipram[(a0 + i) & CHIP_MASK]; if (c < 32 || c > 126) break; name[i] = (char)c; }
        dcall.on = true; dcall.sp = sp; dcall.ret = chip_r16(sp) << 16 | chip_r16(sp + 2);
        dcall.d1 = m68k_get_reg(NULL, M68K_REG_D1);
        amiga_log("DISK %s cmd %u D0=%08x A0=%06x '%s' A1=%06x A5=%06x ret=%06x frame %d", pc == 0x6638 ? "game" : "boot",
                  dcall.d1, m68k_get_reg(NULL, M68K_REG_D0), a0, name, m68k_get_reg(NULL, M68K_REG_A1),
                  m68k_get_reg(NULL, M68K_REG_A5), dcall.ret, cu.frame);
    } else if (dcall.on && pc == dcall.ret && m68k_get_reg(NULL, M68K_REG_A7) == dcall.sp + 4) {
        dcall.on = false;
        amiga_log("DISK   -> D0=%08x D1=%08x", m68k_get_reg(NULL, M68K_REG_D0), m68k_get_reg(NULL, M68K_REG_D1));
    }
}

void hl_instr_hook(unsigned int pc)
{
    pc &= 0xFFFFFF;
    if (seen_op && pc < CHIP_SIZE) {
        uint16_t op = chip_r16(pc);
        unsigned i = pc >> 1;
        if (!seen_flag[i]) { seen_flag[i] = 1; seen_op[i] = op; }
        else if (seen_op[i] != op && code_change_reports < 50) {
            code_change_reports++;
            amiga_log("CODE CHANGED at %06x: was %04x now %04x", pc, seen_op[i], op);
            seen_op[i] = op;
        }
    }
    if (coverage && cu.frame >= coverage_from_frame) coverage[pc >> 4] |= (uint8_t)(1 << ((pc >> 1) & 7));
    if (trace_disk) trace_disk_hook(pc);
    if (pc == 0x6638 || pc == 0x7945C) {                      /* disk routine: native, from the data files */
        uint32_t D[8], A[8];
        for (int i = 0; i < 8; i++) { D[i] = m68k_get_reg(NULL, M68K_REG_D0 + i); A[i] = m68k_get_reg(NULL, M68K_REG_A0 + i); }
        gamedata_disk_call(D, A);
        m68k_set_reg(M68K_REG_D0, D[0]);
        m68k_set_reg(M68K_REG_D1, D[1]);
        uint32_t sp = A[7];
        m68k_set_reg(M68K_REG_A7, sp + 4);
        m68k_set_reg(M68K_REG_PC, (uint32_t)chip_r16(sp) << 16 | chip_r16(sp + 2));
        if (trace_disk) { dcall.on = false; amiga_log("DISK   -> D0=%08x D1=%08x (native)", D[0], D[1]); }
        last_pc = pc;
        return;
    }
    if (pc == STUB_ADDR) amiga_log("unhandled exception, came from pc %06x (vector stub)", last_pc);
    if (pc >= 0xF80000 && !quit_requested) {                 /* jump into Kickstart ROM = the game's QUIT (reboot) */
        amiga_log("game jumped to ROM %06x from %06x: quitting", pc, last_pc);
        quit_requested = true;
        amiga_verbose = 0;
        m68k_end_timeslice();
    }
    last_pc = pc;
}

static void boot_cpu(void)
{
    /* exception vectors point at an RTE stub served by m68k_read_memory_16 */
    for (int v = 2; v < 64; v++) mem_write32((uint32_t)v * 4, STUB_ADDR);
    mem_write32(0, 0x0007FFF0);            /* reset SSP */
    mem_write32(4, 0x00070000);            /* reset PC */
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();
    m68k_set_reg(M68K_REG_SR, 0x0000);     /* user mode, as the boot block runs */
    m68k_set_reg(M68K_REG_USP, 0x0007F000);
    m68k_set_reg(M68K_REG_ISP, 0x0007FFF0);
    m68k_set_reg(M68K_REG_SP, 0x0007F000);
    /* boot block memory probe result for 1 MB chip: D0 = D1 = $80000, D2 = $0F00 */
    m68k_set_reg(M68K_REG_D0, 0x80000);
    m68k_set_reg(M68K_REG_D1, 0x80000);
    m68k_set_reg(M68K_REG_D2, 0x0F00);
    m68k_set_reg(M68K_REG_PC, 0x70000);
}

static void write_coverage(const char *path, bool report)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *cf = fopen(tmp, "w");
    if (!cf) return;
    unsigned n = 0;
    for (unsigned a = 0; a < 0xF80000; a += 2)          /* ROM space excluded */
        if (coverage[a >> 4] & (1 << ((a >> 1) & 7))) { fprintf(cf, "%06x\n", a); n++; }
    fclose(cf);
    rename(tmp, path);
    if (report) fprintf(stderr, "coverage: %u instruction addresses\n", n);
}

static int cycle_debt;

static void run_frame(void)
{
    do {
        int want = 16 - cycle_debt;
        if (want < 1) want = 1;
        int done = m68k_execute(want);
        int total = done + cycle_debt;
        custom_run(total / CPU_PER_CCK);
        cycle_debt = total % CPU_PER_CCK;
    } while (!custom_frame_done() && !quit_requested);
}

int main(int argc, char **argv)
{
    const char *coverage_path = NULL;
    for (int i = 1; i < argc; i++) {
        int used = fe_parse_arg(argc, argv, i);
        if (used) { i += used - 1; continue; }
        if (!strcmp(argv[i], "--coverage") && i + 1 < argc) coverage_path = argv[++i];
        else if (!strcmp(argv[i], "--coverage-from") && i + 1 < argc) coverage_from_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--trace-disk")) trace_disk = true;
        else if (!strcmp(argv[i], "--check-code")) { seen_op = calloc(CHIP_SIZE / 2, 2); seen_flag = calloc(CHIP_SIZE / 2, 1); }
        else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
    }
    if (!fe_load_data()) return 1;
    if (coverage_path) coverage = calloc(1, 1 << 20);
    amiga_boot();
    boot_cpu();
    if (!fe_init("Lemmings harness (internal)")) return 1;
    for (int f = 0; ; f++) {
        if (getenv("HL_VERBOSE_FRAME") && f == atoi(getenv("HL_VERBOSE_FRAME"))) amiga_verbose = 3;
        else if (amiga_verbose == 3) amiga_verbose = 1;
        fe_before_frame(f);
        run_frame();
        if (coverage_path && f % 250 == 249) write_coverage(coverage_path, false);
        if (!fe_after_frame(f) || quit_requested) break;
    }
    fe_shutdown();
    if (coverage_path) write_coverage(coverage_path, true);
    fprintf(stderr, "pc=%06x sr=%04x frames=%d\n", m68k_get_reg(NULL, M68K_REG_PC), m68k_get_reg(NULL, M68K_REG_SR), cu.frame);
    return 0;
}
