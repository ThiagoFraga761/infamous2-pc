/* coop_netui.h - the online co-op widgets both windows draw with Dear ImGui: the Wi-Fi icon with
 * the ping, the state line, the link and stream figures (ping, loss, the adaptive video rate,
 * the sound), the friend's sound controls. The game's panel is ui.cpp's, the friend's window
 * coop_join.cpp's; this is what they share, with no game and no rsx_ui (the JOIN-only client,
 * infamous_join, is built from it). docs/coop/REMOTE_SESSION.md. */
#pragma once

#include <cstddef>

#include "imgui.h"
#include "coop_remote.h"

namespace netui {

/* the port's look (ui.cpp's menus use the same) */
void style();
/* a grey wrapped line */
void hint(const char* t);
/* user/settings.ini, now */
void save_settings();

/* bars lit (0..3) and their colour for the link's state */
int  quality(const cr_status& st, ImU32* col);
/* "12 ms", "reconectando", ... beside the icon */
const char* short_text(const cr_status& st, char* b, size_t n);
/* the icon at p (top-left corner); true when clicked */
bool icon(ImVec2 p, bool clickable);
/* the state in a sentence; host_port: the port shown while hosting */
const char* state_text(const cr_status& st, char* b, size_t n, int host_port);
/* connected: ping, loss, the video's rate (measured / adaptive / ceiling), the picture's figures
 * (from coop_video when linked), the sound's */
void stats_lines(const cr_status& st);
/* the friend's sound: on/off and volume, saved in [coop] */
void audio_controls();
/* "K7QX-M2PD" from what was typed, or "" when it is not a code */
void code_display(const char* in, char* out, size_t n);

} // namespace netui
