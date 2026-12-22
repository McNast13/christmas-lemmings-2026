/* Native runtime for the recompiled game: keeps the chip layer in step with the cycle count
 * of the translated code, routes I/O, delivers interrupts, drives the host front end. */
#ifndef APP_NAME
#define APP_NAME "Christmas Lemmings 2026"   /* set by CMake (APP_NAME) */
#endif
#ifdef _WIN32
#include <SDL3/SDL_main.h>     /* Windows: SDL supplies WinMain, so there is no console window */
#endif
#include "rt.h"
#include "frontend.h"
#include <stdio.h>
#include <stdlib.h>

CpuState rt_cpu;
uint64_t rt_cyc;
uint64_t rt_next_event;

#define SLICE 64                     /* CPU cycles between interrupt checks */

static uint64_t synced;              /* cycles already given to the chip layer */
static int irq_level;
static int frame;

void cpu_set_irq(int level) { irq_level = level; }
int rt_irq_level(void) { return irq_level; }

static void frame_end(void)
{
    if (!fe_after_frame(frame)) { fe_shutdown(); exit(0); }
    frame++;
    fe_before_frame(frame);
}

static void advance(void)
{
    uint64_t d = rt_cyc - synced;
    int cck = (int)(d / CPU_PER_CCK);
    if (cck > 0) {
        custom_run(cck);
        synced += (uint64_t)cck * CPU_PER_CCK;
    }
    if (custom_frame_done()) frame_end();
}

void rt_sync(void)
{
    advance();
    rt_next_event = rt_cyc + SLICE;
}

void rt_catch_up(void) { advance(); }

void rt_stop_wait(uint32_t ipl)
{
    while (irq_level <= (int)ipl && irq_level != 7) { rt_cyc += 8; advance(); }
}

void rt_quit(uint32_t pc)
{
    fprintf(stderr, "game QUIT (jump to ROM %06x)\n", pc);
    fe_shutdown();
    exit(0);
}

void rt_fatal(const char *what, uint32_t pc)
{
    char msg[256];
    snprintf(msg, sizeof msg, "Internal error: %s %06x (frame %d).", what, pc, frame);
    fe_error(APP_NAME, msg);
    fe_shutdown();
    exit(3);
}

uint32_t rt_io_read8(uint32_t a)  { advance(); return mem_read8(a); }
uint32_t rt_io_read16(uint32_t a) { advance(); return mem_read16(a); }
uint32_t rt_io_read32(uint32_t a) { advance(); return mem_read32(a); }
void rt_io_write8(uint32_t a, uint32_t v)  { advance(); mem_write8(a, v); }
void rt_io_write16(uint32_t a, uint32_t v) { advance(); mem_write16(a, v); }
void rt_io_write32(uint32_t a, uint32_t v) { advance(); mem_write32(a, v); }

#define STUB_ADDR 0xEFFFF0           /* exception vectors the game never set (handled in game_run) */

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        int used = fe_parse_arg(argc, argv, i);
        if (!used) { fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
        i += used - 1;
    }
    if (!fe_load_data()) {
        fe_error(APP_NAME, "The game files are missing or damaged. Please download the app again.");
        return 1;
    }
    amiga_boot();
    for (int v = 2; v < 64; v++) mem_write32((uint32_t)v * 4, STUB_ADDR);
    if (!fe_init(APP_NAME)) return 1;

    /* CPU state the boot block leaves: user mode, memory probe result for 1 MB chip */
    rt_cpu.D[0] = 0x80000; rt_cpu.D[1] = 0x80000; rt_cpu.D[2] = 0x0F00;
    rt_cpu.sr = 0x0000;
    rt_cpu.usp = 0x0007F000;
    rt_cpu.A[7] = rt_cpu.usp;
    rt_cpu.ssp = 0x0007FFF0;
    rt_cpu.pc = 0x70000;
    fe_before_frame(0);
    game_run();
    return 0;
}
