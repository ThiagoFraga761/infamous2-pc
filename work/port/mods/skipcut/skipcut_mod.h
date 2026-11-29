/* The skip-cutscenes mod: the player skips the game's videos and cutscenes
 * through the game's own ways of ending them (rpi/skip-cutscenes/REQUEST.md,
 * docs/MODS.md). Built with -DINFAMOUS_MOD_SKIPCUT (on); switched by
 * `[mods] skipcut = 0|1` in user/settings.ini (1 when absent), its options
 * under `[mod.skipcut]`. Off (or not built), nothing in the game's memory is
 * touched and every video and cutscene plays as on the PS3.
 *
 *   - Real-time cutscenes: the game's pause menu has its own "Pular vídeo"
 *     entry, offered only when a script global says cutscenes may be skipped
 *     (off through a new game's prologue). The mod keeps it on.
 *   - Bink videos: holding START (pad Start/Options, keyboard Enter) ends the
 *     video through the player's abort, the same exit as the end of the file.
 *   - The boot logo video is not played (the game treats it as optional). */
#ifndef SKIPCUT_MOD_H
#define SKIPCUT_MOD_H

#include "../../settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From port_settings_export: reads [mod.skipcut], hides the boot logo when
 * asked, and starts the mod's worker thread (once). */
void skipcut_mod_export(const port_settings* s);

/* The Mods tab's switch: writes [mods] skipcut and takes effect at once. */
void skipcut_mod_set_on(int on);

/* From the UI's draw callback, every UI frame: the "hold START" hint while a
 * video plays. Returns 1 while it wants the UI pass to run. */
int skipcut_mod_draw(void);

#ifdef __cplusplus
}

/* The Mods tab's block (ui.cpp builtin_mods). `save` writes the file. */
void skipcut_mod_ui(port_settings& s, void (*save)());
#endif

#endif
