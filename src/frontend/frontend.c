#include "frontend.h"
#include "amiga.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

FeConfig fe = { NULL };

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioStream *audio;
static bool lmb, rmb, quit;
static int lmb_hold, rmb_hold;

int fe_parse_arg(int argc, char **argv, int i)
{
    if (i + 1 < argc && !strcmp(argv[i], "--data")) { fe.data_dir = argv[i + 1]; return 2; }
    return 0;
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
    fe.data_dir = "gamefiles/data_mod";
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
    (void)f;
    {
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
                           (cmd && (sc == SDL_SCANCODE_F || sc == SDL_SCANCODE_RETURN)) ||
                           ((e.key.mod & SDL_KMOD_ALT) && sc == SDL_SCANCODE_RETURN))) {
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
}

bool fe_after_frame(int f)
{
    int16_t abuf[4096 * 2];
    int n;
    while ((n = paula_fetch(abuf, 4096)) > 0) {
        /* keep latency bounded: skip audio if more than ~120 ms is already queued */
        if (audio && SDL_GetAudioStreamQueued(audio) < 48000 * 4 * 120 / 1000)
            SDL_PutAudioStreamData(audio, abuf, n * 4);
    }
    (void)f;
    {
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
    return !quit;
}

void fe_error(const char *title, const char *msg)
{
    fprintf(stderr, "%s: %s\n", title, msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, msg, win);
}

void fe_shutdown(void)
{
    SDL_Quit();
}
