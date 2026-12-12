/* Disassemble every executed instruction address in a coverage list (from a memory dump),
 * print a mnemonic histogram. Uses Musashi's disassembler. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "m68k.h"
static unsigned char *mem;
static unsigned msize;
unsigned int m68k_read_disassembler_8(unsigned int a) { return a < msize ? mem[a] : 0; }
unsigned int m68k_read_disassembler_16(unsigned int a) { return a + 1 < msize ? (mem[a] << 8 | mem[a + 1]) : 0; }
unsigned int m68k_read_disassembler_32(unsigned int a) { return (m68k_read_disassembler_16(a) << 16) | m68k_read_disassembler_16(a + 2); }
unsigned int m68k_read_memory_8(unsigned int a) { return m68k_read_disassembler_8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return m68k_read_disassembler_16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return m68k_read_disassembler_32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) {}
void m68k_write_memory_16(unsigned int a, unsigned int v) {}
void m68k_write_memory_32(unsigned int a, unsigned int v) {}
void hl_instr_hook(unsigned int pc) {}
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); msize = ftell(f); fseek(f, 0, SEEK_SET);
    mem = malloc(msize); fread(mem, 1, msize, f); fclose(f);
    FILE *c = fopen(argv[2], "r");
    char line[64], buf[256];
    bool full = argc > 3;
    while (fgets(line, sizeof line, c)) {
        unsigned a = strtoul(line, NULL, 16);
        int n = m68k_disassemble(buf, a, M68K_CPU_TYPE_68000);
        if (full) printf("%06x  %-40s ; %d\n", a, buf, n);
        else { char *sp = strchr(buf, ' '); if (sp) *sp = 0; puts(buf); }
    }
    return 0;
}
