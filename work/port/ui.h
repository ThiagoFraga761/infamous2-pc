/* The port's screens over the game window (ui.cpp). */
#ifndef PORT_UI_H
#define PORT_UI_H

/* Hook the in-game menu, the FPS counter and the start screen into rsx_ui.
 * After the settings are loaded, before the rsx thread starts. argv is kept
 * for starting the process again with new settings. */
void port_ui_init(int argc, char** argv);

/* The rsx thread, once its backend is up: show the start screen if it is
 * wanted and the UI runs, else let the boot go on. */
void port_ui_backend_ready(void);

/* The main thread, before the guest boots: wait until the start screen's
 * "Play" (returns at once when there is none). */
void port_ui_wait_start(void);

/* Whether the start screen is showing (the boot keeps the window fresh at a
 * calmer pace then). */
int port_ui_start_screen(void);

/* PS3RECOMP_RT_ASPECT=auto and PS3RECOMP_ASPECT=auto (the Ultrawide option,
 * or play.sh) become the shape of the monitor the window opens on, as WxH,
 * or are removed -- 16:9 -- when it is not wider than 16:9 or no window
 * opens. The SPUs, the backend and the camera wrap each read these once and
 * have to agree, so this runs in main before any thread that reads the
 * environment starts. */
void port_resolve_aspect_auto(void);
/* SDL's pad and audio subsystems up on the main thread, before the rsx and
 * guest threads exist (ui.cpp says why). main, after the settings. */
void port_sdl_preinit(void);
/* Co-op split screen: wait for the window's shape (rsx_window_shape_hook) before the
 * environment is read by anyone else; a no-op without the split. */
void port_split_wait_shape(void);

#ifdef INFAMOUS_COOP
/* Online co-op in the host's world (coop_session.c): the friend's pad onto port 1, the
 * settings into the session, and PS3RECOMP_COOP_HOST=<port> hosting from the start. main,
 * after coop_start. */
void port_coop_boot(void);
/* JOIN mode: the friend's thin client. No game: a window with the host's picture of P2, the
 * local pad sent to the host, the Wi-Fi icon and its panel. Returns the process's exit code.
 * addr may be empty (the panel opens to type one). */
int  port_coop_join_main(int argc, char** argv, const char* addr);
#endif

#endif
