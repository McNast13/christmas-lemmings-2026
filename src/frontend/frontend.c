#include "frontend.h"
#include "amiga.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

FeConfig fe = { NULL, false, -1 };

static const char *shot_prefix = "shot";
static int shot_every;
static const char *wav_path;
static FILE *wav;
static uint32_t wav_bytes;

typedef struct { int frame; unsigned addr, val; } Poke;
static Poke pokes[16];
static int npokes;
typedef struct { int frame; const char *path; } Dump;
static Dump dumps[16];
static int ndumps;
typedef struct { int frame, dx, dy, rel; } Click;
static Click clicks[64];
static int nclicks;

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioStream *audio;
static bool lmb, rmb, quit;
static int lmb_hold, rmb_hold;

int fe_parse_arg(int argc, char **argv, int i)
{
    const char *a = argv[i];
    bool has = i + 1 < argc;
    if (!strcmp(a, "--headless")) { fe.headless = true; return 1; }
    if (!has) return 0;
    const char *v = argv[i + 1];
    if (!strcmp(a, "--data")) fe.data_dir = v;
    else if (!strcmp(a, "--frames")) fe.frames = atoi(v);
    else if (!strcmp(a, "--shot-every")) shot_every = atoi(v);
    else if (!strcmp(a, "--shot-prefix")) shot_prefix = v;
    else if (!strcmp(a, "--wav")) wav_path = v;
    else if (!strcmp(a, "--verbose")) amiga_verbose = atoi(v);
    else if (!strcmp(a, "--poke") && npokes < 16) {
        sscanf(v, "%d:%x:%x", &pokes[npokes].frame, &pokes[npokes].addr, &pokes[npokes].val);
        npokes++;
    } else if (!strcmp(a, "--level") && npokes < 16) {
        /* debug: start at level N (1-4). $822B holds the 0-based level; the menu is up by frame 1250 */
        pokes[npokes].frame = 1250; pokes[npokes].addr = 0x822B; pokes[npokes].val = (unsigned)(atoi(v) - 1) & 3;
        npokes++;
    } else if (!strcmp(a, "--dump") && ndumps < 16) {
        dumps[ndumps].frame = atoi(v);
        const char *c = strchr(v, ':');
        dumps[ndumps++].path = c ? c + 1 : "dump.bin";
    } else if ((!strcmp(a, "--click") || !strcmp(a, "--clickrel")) && nclicks < 64) {
        Click c = { .rel = !strcmp(a, "--clickrel") };
        sscanf(v, "%d:%d:%d", &c.frame, &c.dx, &c.dy);
        clicks[nclicks++] = c;
    } else return 0;
    return 2;
}

bool fe_load_data(void)
{
    if (fe.data_dir) return gamedata_load(fe.data_dir);
    /* inside the app bundle SDL_GetBasePath() is Contents/Resources/ */
    static char bundled[1024];
    const char *base = SDL_GetBasePath();
    if (base) {
        snprintf(bundled, sizeof bundled, "%sdata", base);
        FILE *f = NULL;
        char probe[1100];
        snprintf(probe, sizeof probe, "%s/loader.bin", bundled);
        if ((f = fopen(probe, "rb"))) { fclose(f); fe.data_dir = bundled; return gamedata_load(bundled); }
    }
    fe.data_dir = "gamefiles/data";
    return gamedata_load(fe.data_dir);
}

void amiga_boot(void)
{
    memset(chipram, 0, sizeof chipram);
    custom_reset();
    cia_reset();
    paula_reset();
    /* do the boot block's job (no Kickstart): the 4 KB loader goes to $70000 */
    memcpy(&chipram[0x70000], gamedata_loader(), 0x1000);
    /* Kickstart leaves the master interrupt enable and disk DMA on */
    cu.intena = 0x4000;
    cu.dmacon = 0x0200 | 0x0010;
}

bool fe_init(const char *title)
{
    if (wav_path) {
        wav = fopen(wav_path, "wb");
        if (wav) { uint8_t z[44] = { 0 }; fwrite(z, 1, 44, wav); }
    }
    if (fe.headless) return true;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return false; }
    /* up to 2x the 704x576 picture, but no more than 90% of the usable screen */
    float scale = 2.0f;
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
        float sw = 0.9f * (float)usable.w / CANVAS_W, sh = 0.9f * (float)usable.h / (CANVAS_H * 2);
        if (sw < scale) scale = sw;
        if (sh < scale) scale = sh;
        if (scale < 1.0f) scale = 1.0f;
    }
    win = SDL_CreateWindow(title, (int)(CANVAS_W * scale), (int)(CANVAS_H * 2 * scale),
                           SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return false; }
    ren = SDL_CreateRenderer(win, NULL);
    SDL_SetRenderVSync(ren, 0);       /* paced to PAL 50 Hz in fe_after_frame, not to the display */
    SDL_SetRenderLogicalPresentation(ren, CANVAS_W, CANVAS_H * 2, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, CANVAS_W, CANVAS_H);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 48000 };
    audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (audio) SDL_ResumeAudioStreamDevice(audio);
    SDL_SetWindowRelativeMouseMode(win, true);
    return true;
}

/* SDL scancode -> Amiga raw keycode */
static int amiga_key(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) return 0x50 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return 0x01 + (sc - SDL_SCANCODE_1);
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        static const uint8_t letters[26] = {
            0x20, 0x35, 0x33, 0x22, 0x12, 0x23, 0x24, 0x25, 0x17, 0x26, 0x27, 0x28, 0x37,   /* a-m */
            0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14, 0x16, 0x34, 0x11, 0x32, 0x15, 0x31 }; /* n-z */
        return letters[sc - SDL_SCANCODE_A];
    }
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
    case SDL_SCANCODE_LSHIFT: return 0x60;
    case SDL_SCANCODE_RSHIFT: return 0x61;
    default: return -1;
    }
}

void fe_before_frame(int f)
{
    if (!fe.headless) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) quit = true;
            else if (e.type == SDL_EVENT_MOUSE_MOTION) input_mouse_move((int)e.motion.xrel, (int)e.motion.yrel);
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !SDL_GetWindowRelativeMouseMode(win)) {
                SDL_SetWindowRelativeMouseMode(win, true);   /* click to take the mouse back (F12 frees it) */
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                bool d = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                /* a quick tap can press and release within one frame: hold presses for
                 * at least 3 frames so the game's once-per-frame poll sees them */
                if (e.button.button == SDL_BUTTON_LEFT) { lmb = d; if (d) lmb_hold = 3; }
                if (e.button.button == SDL_BUTTON_RIGHT) { rmb = d; if (d) rmb_hold = 3; }
            } else if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
                bool down = e.type == SDL_EVENT_KEY_DOWN, cmd = (e.key.mod & SDL_KMOD_GUI) != 0;
                SDL_Scancode sc = e.key.scancode;
                if (down && sc == SDL_SCANCODE_F12) {
                    SDL_SetWindowRelativeMouseMode(win, !SDL_GetWindowRelativeMouseMode(win));
                } else if (down && !e.key.repeat && (sc == SDL_SCANCODE_F11 ||
                           (cmd && (sc == SDL_SCANCODE_F || sc == SDL_SCANCODE_RETURN)))) {
                    bool fs = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
                    SDL_SetWindowFullscreen(win, !fs);
                } else if (cmd && down) {
                    /* Cmd shortcuts belong to macOS (Cmd+Q quits through the app menu) */
                } else if (!e.key.repeat) {
                    int k = amiga_key(e.key.scancode);
                    if (k >= 0) cia_key_event((uint8_t)k, e.type == SDL_EVENT_KEY_DOWN);
                }
            }
        }
        input_mouse_buttons(lmb || lmb_hold > 0, rmb || rmb_hold > 0);
        if (lmb_hold > 0) lmb_hold--;
        if (rmb_hold > 0) rmb_hold--;
    }
    /* scripted clicks: from frame F, park the pointer in the top-left corner (60 frames),
     * move to (x, y) counts from there (60 frames), then click. --clickrel skips the parking
     * (which scrolls the level view) and moves by (x, y) from wherever the pointer is. */
    for (int c = 0; c < nclicks; c++) {
        int t = f - clicks[c].frame;
        if (t >= 0 && t < 60 && !clicks[c].rel) input_mouse_move(-8, -8);
        else if (t >= 60 && t < 120) {
            int k = t - 60;
            int px = clicks[c].dx * k / 60, nx = clicks[c].dx * (k + 1) / 60;
            int py = clicks[c].dy * k / 60, ny = clicks[c].dy * (k + 1) / 60;
            input_mouse_move(nx - px, ny - py);
        }
        if (t == 125) input_mouse_buttons(true, false);
        if (t == 130) input_mouse_buttons(false, false);
    }
    for (int k = 0; k < npokes; k++) if (pokes[k].frame == f) mem_write8(pokes[k].addr, pokes[k].val);
    gamedata_banner_apply();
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

bool fe_after_frame(int f)
{
    int16_t abuf[4096 * 2];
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
    if (!fe.headless) {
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
    if (quit) return false;
    if (fe.frames >= 0 && f + 1 >= fe.frames) return false;
    return true;
}

void fe_error(const char *title, const char *msg)
{
    fprintf(stderr, "%s: %s\n", title, msg);
    if (!fe.headless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, msg, win);
}

void fe_shutdown(void)
{
    if (wav) {
        uint8_t h[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
                          0x80,0xBB,0,0, 0x00,0xEE,0x02,0, 4,0, 16,0, 'd','a','t','a', 0,0,0,0 };
        uint32_t riff = wav_bytes + 36;
        memcpy(h + 4, &riff, 4);
        memcpy(h + 40, &wav_bytes, 4);
        fseek(wav, 0, SEEK_SET);
        fwrite(h, 1, 44, wav);
        fclose(wav);
        wav = NULL;
    }
    if (!fe.headless) SDL_Quit();
}
