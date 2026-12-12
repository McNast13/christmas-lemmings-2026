/* Internal emulator harness: Musashi 68000 + the native chip layer.
 * Development tool only (reference + code capture); never shipped.
 *
 *   lemmings_harness [--adf path] [--headless] [--frames N] [--shot-every N] [--shot-prefix p]
 *                    [--coverage file] [--verbose N] [--click f:x:y ...]
 */
#include "../amiga/amiga.h"
#include "m68k.h"
#include <SDL3/SDL.h>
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

void hl_instr_hook(unsigned int pc)
{
    pc &= 0xFFFFFF;
    if (coverage && cu.frame >= coverage_from_frame) coverage[pc >> 4] |= (uint8_t)(1 << ((pc >> 1) & 7));
    if (pc == STUB_ADDR) amiga_log("unhandled exception, came from pc %06x (vector stub)", last_pc);
    if (pc >= 0xF80000 && !quit_requested) {                 /* jump into Kickstart ROM = the game's QUIT (reboot) */
        amiga_log("game jumped to ROM %06x from %06x: quitting", pc, last_pc);
        quit_requested = true;
        amiga_verbose = 0;
        m68k_end_timeslice();
    }
    last_pc = pc;
}

/* ---------------- helpers ---------------- */
static uint8_t *load_file(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    *size = (uint32_t)n;
    return buf;
}

static void save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int w = CANVAS_W, h = CANVAS_H * 2;      /* double lines for a sensible aspect */
    uint32_t rowbytes = (uint32_t)w * 3, size = 54 + rowbytes * (uint32_t)h;
    uint8_t hdr[54] = { 'B', 'M' };
    hdr[2] = size; hdr[3] = size >> 8; hdr[4] = size >> 16; hdr[5] = size >> 24;
    hdr[10] = 54; hdr[14] = 40;
    hdr[18] = w; hdr[19] = w >> 8; hdr[22] = h; hdr[23] = h >> 8;
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    for (int y = h - 1; y >= 0; y--) {
        const uint32_t *row = &canvas[(y / 2) * CANVAS_W];
        for (int x = 0; x < w; x++) {
            uint8_t px[3] = { (uint8_t)row[x], (uint8_t)(row[x] >> 8), (uint8_t)(row[x] >> 16) };
            fwrite(px, 1, 3, f);
        }
    }
    fclose(f);
}

static void boot(const uint8_t *adf)
{
    memset(chipram, 0, sizeof chipram);
    custom_reset();
    cia_reset();
    paula_reset();
    floppy_insert(adf, 901120);

    /* exception vectors point at an RTE stub served by m68k_read_memory_16 */
    for (int v = 2; v < 64; v++) mem_write32((uint32_t)v * 4, STUB_ADDR);
    mem_write32(0, 0x0007FFF0);            /* reset SSP */
    mem_write32(4, 0x00070000);            /* reset PC */

    /* do the boot block's job (no Kickstart): load the 4 KB loader and jump to it */
    memcpy(&chipram[0x70000], adf + 0xBB200, 0x1000);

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
    /* Kickstart leaves the master interrupt enable and some DMA on */
    cu.intena = 0x4000;
    cu.dmacon = 0x0200 | 0x0010;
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

/* SDL scancode -> Amiga raw keycode */
static int amiga_key(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) return 0x50 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return 0x01 + (sc - SDL_SCANCODE_1);
    switch (sc) {
    case SDL_SCANCODE_0: return 0x0A;
    case SDL_SCANCODE_ESCAPE: return 0x45;
    case SDL_SCANCODE_SPACE: return 0x40;
    case SDL_SCANCODE_RETURN: return 0x44;
    case SDL_SCANCODE_BACKSPACE: return 0x41;
    case SDL_SCANCODE_TAB: return 0x42;
    case SDL_SCANCODE_UP: return 0x4C;
    case SDL_SCANCODE_DOWN: return 0x4D;
    case SDL_SCANCODE_RIGHT: return 0x4E;
    case SDL_SCANCODE_LEFT: return 0x4F;
    case SDL_SCANCODE_P: return 0x19;
    case SDL_SCANCODE_Q: return 0x10;
    case SDL_SCANCODE_A: return 0x20;
    case SDL_SCANCODE_S: return 0x21;
    case SDL_SCANCODE_D: return 0x22;
    case SDL_SCANCODE_F: return 0x23;
    case SDL_SCANCODE_G: return 0x24;
    case SDL_SCANCODE_H: return 0x25;
    case SDL_SCANCODE_J: return 0x26;
    case SDL_SCANCODE_K: return 0x27;
    case SDL_SCANCODE_L: return 0x28;
    case SDL_SCANCODE_Z: return 0x31;
    case SDL_SCANCODE_X: return 0x32;
    case SDL_SCANCODE_C: return 0x33;
    case SDL_SCANCODE_V: return 0x34;
    case SDL_SCANCODE_B: return 0x35;
    case SDL_SCANCODE_N: return 0x36;
    case SDL_SCANCODE_M: return 0x37;
    case SDL_SCANCODE_LSHIFT: return 0x60;
    case SDL_SCANCODE_RSHIFT: return 0x61;
    default: return -1;
    }
}

/* scripted input for headless runs: --click frame:dx:dy moves the mouse then clicks */
typedef struct { int frame; unsigned addr, val; } Poke;
static Poke pokes[16];
static int npokes;
typedef struct { int frame; const char *path; } Dump;
static Dump dumps[16];
static int ndumps;
typedef struct { int frame, dx, dy; } Click;
static Click clicks[64];
static int nclicks;

int main(int argc, char **argv)
{
    const char *adf_path = "gamefiles/newyear1992.adf";
    const char *shot_prefix = "shot";
    const char *coverage_path = NULL;
    const char *wav_path = NULL;
    bool headless = false;
    int frames = -1, shot_every = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--adf") && i + 1 < argc) adf_path = argv[++i];
        else if (!strcmp(argv[i], "--headless")) headless = true;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-every") && i + 1 < argc) shot_every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-prefix") && i + 1 < argc) shot_prefix = argv[++i];
        else if (!strcmp(argv[i], "--coverage") && i + 1 < argc) coverage_path = argv[++i];
        else if (!strcmp(argv[i], "--coverage-from") && i + 1 < argc) coverage_from_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav_path = argv[++i];
        else if (!strcmp(argv[i], "--poke") && i + 1 < argc && npokes < 16) {
            sscanf(argv[++i], "%d:%x:%x", &pokes[npokes].frame, &pokes[npokes].addr, &pokes[npokes].val);
            npokes++;
        }
        else if (!strcmp(argv[i], "--level") && i + 1 < argc && npokes < 16) {
            /* debug: start at level N (1-4). $822B holds the 0-based level; the menu is up by frame 1250 */
            pokes[npokes].frame = 1250; pokes[npokes].addr = 0x822B; pokes[npokes].val = (unsigned)(atoi(argv[++i]) - 1) & 3;
            npokes++;
        }
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc && ndumps < 16) {
            char *a = argv[++i];
            dumps[ndumps].frame = atoi(a);
            char *c = strchr(a, ':');
            dumps[ndumps++].path = c ? c + 1 : "dump.bin";
        }
        else if (!strcmp(argv[i], "--verbose") && i + 1 < argc) amiga_verbose = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--click") && i + 1 < argc && nclicks < 64) {
            Click c = { 0 };
            sscanf(argv[++i], "%d:%d:%d", &c.frame, &c.dx, &c.dy);
            clicks[nclicks++] = c;
        } else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
    }

    uint32_t size;
    uint8_t *adf = load_file(adf_path, &size);
    if (!adf || size != 901120) { fprintf(stderr, "cannot load ADF %s\n", adf_path); return 1; }
    if (coverage_path) coverage = calloc(1, 1 << 20);
    boot(adf);

    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tex = NULL;
    SDL_AudioStream *audio = NULL;
    if (!headless) {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
        win = SDL_CreateWindow("Lemmings harness (internal)", CANVAS_W * 2, CANVAS_H * 4, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        ren = SDL_CreateRenderer(win, NULL);
        SDL_SetRenderVSync(ren, 0);       /* paced to PAL 50 Hz below, not to the display */
        SDL_SetRenderLogicalPresentation(ren, CANVAS_W, CANVAS_H * 2, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, CANVAS_W, CANVAS_H);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 48000 };
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (audio) SDL_ResumeAudioStreamDevice(audio);
        SDL_SetWindowRelativeMouseMode(win, true);
    }

    FILE *wav = wav_path ? fopen(wav_path, "wb") : NULL;
    uint32_t wav_bytes = 0;
    if (wav) { uint8_t z[44] = { 0 }; fwrite(z, 1, 44, wav); }
    bool lmb = false, rmb = false;
    int lmb_hold = 0, rmb_hold = 0;
    int16_t abuf[4096 * 2];
    for (int f = 0; frames < 0 || f < frames; f++) {
        if (!headless) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_EVENT_QUIT) frames = f;
                else if (e.type == SDL_EVENT_MOUSE_MOTION) input_mouse_move((int)e.motion.xrel, (int)e.motion.yrel);
                else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    bool d = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    /* a quick tap can press and release within one frame: hold presses for
                     * at least 3 frames so the game's once-per-frame poll sees them */
                    if (e.button.button == SDL_BUTTON_LEFT) { lmb = d; if (d) lmb_hold = 3; }
                    if (e.button.button == SDL_BUTTON_RIGHT) { rmb = d; if (d) rmb_hold = 3; }
                } else if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
                    if (e.key.scancode == SDL_SCANCODE_F12 && e.type == SDL_EVENT_KEY_DOWN) {
                        bool rel = SDL_GetWindowRelativeMouseMode(win);
                        SDL_SetWindowRelativeMouseMode(win, !rel);
                    } else if (!e.key.repeat) {
                        int k = amiga_key(e.key.scancode);
                        if (k >= 0) cia_key_event((uint8_t)k, e.type == SDL_EVENT_KEY_DOWN);
                    }
                }
            }
        }
        if (!headless) {
            input_mouse_buttons(lmb || lmb_hold > 0, rmb || rmb_hold > 0);
            if (lmb_hold > 0) lmb_hold--;
            if (rmb_hold > 0) rmb_hold--;
        }
        /* scripted clicks: from frame F, park the pointer in the top-left corner (60 frames),
         * move to (x, y) counts from there (60 frames), then click */
        for (int c = 0; c < nclicks; c++) {
            int t = f - clicks[c].frame;
            if (t >= 0 && t < 60) input_mouse_move(-8, -8);
            else if (t >= 60 && t < 120) {
                int k = t - 60;
                int px = clicks[c].dx * k / 60, nx = clicks[c].dx * (k + 1) / 60;
                int py = clicks[c].dy * k / 60, ny = clicks[c].dy * (k + 1) / 60;
                input_mouse_move(nx - px, ny - py);
            }
            if (t == 125) input_mouse_buttons(true, false);
            if (t == 130) input_mouse_buttons(false, false);
        }
        if (getenv("HL_VERBOSE_FRAME") && f == atoi(getenv("HL_VERBOSE_FRAME"))) amiga_verbose = 3;
        else if (amiga_verbose == 3) amiga_verbose = 1;
        for (int k = 0; k < npokes; k++) if (pokes[k].frame == f) mem_write8(pokes[k].addr, pokes[k].val);
        run_frame();
        if (quit_requested) frames = f;
        if (coverage_path && f % 250 == 249) write_coverage(coverage_path, false);
        int n;
        while ((n = paula_fetch(abuf, 4096)) > 0) {
            if (wav) { fwrite(abuf, 4, (size_t)n, wav); wav_bytes += (uint32_t)n * 4; }
            /* keep latency bounded: skip audio if more than ~120 ms is already queued */
            if (audio && SDL_GetAudioStreamQueued(audio) < 48000 * 4 * 120 / 1000)
                SDL_PutAudioStreamData(audio, abuf, n * 4);
        }
        for (int d = 0; d < ndumps; d++) if (dumps[d].frame == f) {
            FILE *df = fopen(dumps[d].path, "wb");
            if (df) { fwrite(chipram, 1, sizeof chipram, df); fclose(df); }
        }
        if (shot_every && f % shot_every == 0) {
            char p[512];
            snprintf(p, sizeof p, "%s_%05d.bmp", shot_prefix, f);
            save_bmp(p);
        }
        if (!headless) {
            SDL_UpdateTexture(tex, NULL, canvas, CANVAS_W * 4);
            SDL_RenderClear(ren);
            SDL_RenderTexture(ren, tex, NULL, NULL);
            SDL_RenderPresent(ren);
            /* PAL frame = 313 lines x 227 colour clocks / 3.546895 MHz = 20.03 ms */
            static Uint64 next_ns;
            const Uint64 frame_ns = 20033000;
            Uint64 now = SDL_GetTicksNS();
            if (!next_ns || now > next_ns + 5 * frame_ns) next_ns = now;
            next_ns += frame_ns;
            if (next_ns > now) SDL_DelayPrecise(next_ns - now);
        }
    }

    if (wav) {
        uint8_t h[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
                          0x80,0xBB,0,0, 0x00,0xEE,0x02,0, 4,0, 16,0, 'd','a','t','a', 0,0,0,0 };
        uint32_t riff = wav_bytes + 36;
        memcpy(h + 4, &riff, 4);
        memcpy(h + 40, &wav_bytes, 4);
        fseek(wav, 0, SEEK_SET);
        fwrite(h, 1, 44, wav);
        fclose(wav);
    }
    if (coverage_path) write_coverage(coverage_path, true);
    fprintf(stderr, "pc=%06x sr=%04x frames=%d\n", m68k_get_reg(NULL, M68K_REG_PC), m68k_get_reg(NULL, M68K_REG_SR), cu.frame);
    if (!headless) SDL_Quit();
    return 0;
}
