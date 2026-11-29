/* The Mods tab's community-mods block (modfmt_ui.cpp). `save` writes settings.ini. */
#ifndef PORT_MODFMT_UI_H
#define PORT_MODFMT_UI_H
#include "settings.h"
void community_mods_ui(port_settings& s, void (*save)());          /* both blocks below, for the in-game menu */
void community_mods_installed_ui(port_settings& s, void (*save)()); /* the installed mods as cards */
void community_mods_add_ui(port_settings& s, void (*save)());       /* install from a zip */
int community_mods_count(port_settings& s, int* enabled, void (*save)());           /* installed, and how many are on */
#endif
