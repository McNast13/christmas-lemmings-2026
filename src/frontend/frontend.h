/* Host front end: SDL3 window, audio and input. */
#ifndef FRONTEND_H
#define FRONTEND_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *data_dir;  /* game files folder (--data, else the app bundle's, else gamefiles/data_mod) */
} FeConfig;

extern FeConfig fe;

/* returns number of argv entries consumed at argv[i] (0 = not a front-end option) */
int  fe_parse_arg(int argc, char **argv, int i);
bool fe_init(const char *title);
bool fe_load_data(void);             /* loads the game files (--data, the app bundle, or gamefiles/data_mod) */
void amiga_boot(void);               /* reset chips, place the loader at $70000 */

void fe_before_frame(int frame);     /* host events -> Amiga input, banner text */
bool fe_after_frame(int frame);      /* audio, present, pace; false = window closed */
void fe_shutdown(void);
void fe_error(const char *title, const char *msg);   /* stderr, plus a dialog */

#endif
