/* Host front end shared by the internal harness and the native build:
 * SDL3 window/audio/input, scripted test input, screenshots, WAV capture, memory dumps. */
#ifndef FRONTEND_H
#define FRONTEND_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *data_dir;  /* game files from tools/unpack_disk.py */
    bool headless;
    int frames;            /* stop after this many frames (-1 = run until closed) */
} FeConfig;

extern FeConfig fe;

/* returns number of argv entries consumed at argv[i] (0 = not a front-end option) */
int  fe_parse_arg(int argc, char **argv, int i);
bool fe_init(const char *title);
bool fe_load_data(void);             /* loads the game files (--data, the app bundle, or gamefiles/data) */
void amiga_boot(void);               /* reset chips, place the loader at $70000 */

void fe_before_frame(int frame);     /* host events -> Amiga input, scripted input, pokes */
bool fe_after_frame(int frame);      /* audio, dumps, shots, present, pace; false = stop */
void fe_shutdown(void);
void fe_error(const char *title, const char *msg);   /* stderr, plus a dialog unless headless */

#endif
