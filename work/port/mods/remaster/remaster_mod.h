/* The remaster mod: picture options beyond what the PS3 drew, kept out of
 * the base port (docs/MODS.md, docs/REMASTER.md). Built with
 * -DINFAMOUS_MOD_REMASTER=ON; switched by `[mods] remaster = 0|1` in
 * user/settings.ini, its options under `[mod.remaster]`. Off (or not built),
 * none of the variables below is set and the renderer draws what the PS3
 * did. Everything it does is through environment variables the renderer
 * already reads, so the hooks in the base are the reads themselves. */
#ifndef REMASTER_MOD_H
#define REMASTER_MOD_H

#include "../../settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From port_settings_export: the [mod.remaster] options as variables, each
 * below one already set. */
void remaster_mod_export(const port_settings* s);

#ifdef __cplusplus
}

/* The Mods tab's remaster block (ui.cpp page_mods). `save` writes the file. */
void remaster_mod_ui(port_settings& s, void (*save)());
#endif

#endif
