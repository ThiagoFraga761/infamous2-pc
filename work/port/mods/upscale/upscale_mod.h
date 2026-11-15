/* The temporal upscaler mod: motion vectors, projection jitter and FSR 2 /
 * DLSS / XeSS in the present chain, kept out of the base port (docs/MODS.md,
 * docs/UPSCALERS.md). Built with -DINFAMOUS_MOD_UPSCALE=ON; switched by
 * `[mods] upscale = 0|1` in user/settings.ini, its options under
 * `[mod.upscale]`. Off (or not built), no hook is installed: the viewport
 * transform carries no jitter and the present chain is the base port's. */
#ifndef UPSCALE_MOD_H
#define UPSCALE_MOD_H

#include "../../settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From port_settings_export: [mods] upscale and [mod.upscale] as the
 * variables upscale_mod_init reads, each below one already set. */
void upscale_mod_export(const port_settings* s);

/* From main, before the video and guest threads start (after the aspect is
 * resolved): installs the renderer hooks when PS3RECOMP_MOD_UPSCALE=1, and
 * turns the quality preset into the render size. */
void upscale_mod_init(void);

/* What the UI shows: which upscalers this build and this machine can run.
 * Filled once the device exists; before that, what was compiled in. */
enum { UPSCALE_M_FSR2, UPSCALE_M_FSR3, UPSCALE_M_FSR4, UPSCALE_M_DLSS, UPSCALE_M_XESS, UPSCALE_M_N };
typedef struct upscale_mod_caps {
    int  built[UPSCALE_M_N];
    int  run[UPSCALE_M_N];        /* -1 not known yet, 0 no, 1 yes */
    char why[UPSCALE_M_N][96];    /* when it cannot run */
} upscale_mod_caps;
void upscale_mod_get_caps(upscale_mod_caps* out);

#ifdef __cplusplus
}

/* The Mods tab's upscaler block (ui.cpp page_mods). `save` writes the file. */
void upscale_mod_ui(port_settings& s, void (*save)());
#endif

#endif
