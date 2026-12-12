/* Memory map: chip RAM, CIAs, custom registers. */
#include "amiga.h"
#include <stdarg.h>
#include <stdio.h>

uint8_t chipram[CHIP_SIZE];
int amiga_verbose = 0;

void amiga_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[f%d v%3d h%3d] ", cu.frame, cu.vpos, cu.hpos);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static int unmapped_reports;

static void unmapped(const char *what, uint32_t a)
{
    if (a >= 0xF80000) return;            /* ROM space: only reached when the game quits */
    if (unmapped_reports < 32) {
        unmapped_reports++;
        amiga_log("unmapped %s at %06x", what, a);
    }
}

uint32_t mem_read8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < 0x200000) return chipram[a & CHIP_MASK];
    if ((a & 0xFF0000) == 0xBF0000) {
        if ((a & 0xF000) == 0xE000 && (a & 1)) return cia_read(&cia_a, (a >> 8) & 15);
        if ((a & 0xF000) == 0xD000 && !(a & 1)) return cia_read(&cia_b, (a >> 8) & 15);
        return 0xFF;
    }
    if ((a & 0xFFF000) == 0xDFF000) {
        uint16_t w = custom_read(a & 0x1FE);
        return (a & 1) ? (w & 0xFF) : (w >> 8);
    }
    unmapped("read8", a);
    return 0;
}

uint32_t mem_read16(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < 0x200000) return chip_r16(a);
    if ((a & 0xFFF000) == 0xDFF000) return custom_read(a & 0x1FE);
    if ((a & 0xFF0000) == 0xBF0000) return (mem_read8(a) << 8) | mem_read8(a + 1);
    unmapped("read16", a);
    return 0;
}

uint32_t mem_read32(uint32_t a)
{
    return (mem_read16(a) << 16) | mem_read16(a + 2);
}

void mem_write8(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    v &= 0xFF;
    if (a < 0x200000) { chipram[a & CHIP_MASK] = (uint8_t)v; return; }
    if ((a & 0xFF0000) == 0xBF0000) {
        if ((a & 0xF000) == 0xE000 && (a & 1)) cia_write(&cia_a, (a >> 8) & 15, (uint8_t)v);
        else if ((a & 0xF000) == 0xD000 && !(a & 1)) cia_write(&cia_b, (a >> 8) & 15, (uint8_t)v);
        return;
    }
    if ((a & 0xFFF000) == 0xDFF000) {
        /* byte writes to custom registers put the byte on both halves of the bus */
        custom_write(a & 0x1FE, (uint16_t)(v << 8 | v));
        return;
    }
    unmapped("write8", a);
}

void mem_write16(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFF;
    if (a < 0x200000) { chip_w16(a, (uint16_t)v); return; }
    if ((a & 0xFFF000) == 0xDFF000) { custom_write(a & 0x1FE, (uint16_t)v); return; }
    if ((a & 0xFF0000) == 0xBF0000) { mem_write8(a, v >> 8); mem_write8(a + 1, v); return; }
    unmapped("write16", a);
}

void mem_write32(uint32_t a, uint32_t v)
{
    mem_write16(a, v >> 16);
    mem_write16(a + 2, v & 0xFFFF);
}
