/* join_main.cpp - infamous_join, the friend's client for online co-op, on its own.
 *
 * It is coop_join.cpp's window and nothing else: the session, the video decoder and presenter,
 * the audio, Dear ImGui. None of the game is in it -- no lifted code, no PS3 runtime, no disc --
 * so it can be handed to a friend (scripts/kit/make_join.sh, the CI's release asset).
 *
 *   infamous_join <host ip[:port]>[#CODE] [--code CODE]
 *   infamous_join --version      the build id, FFmpeg and Opus in it, and their licences */
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "coop_session.h"
#include "ui.h"
#ifdef COOP_HAVE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
}
#endif
#ifdef COOP_HAVE_OPUS
#include <opus.h>
#endif

extern "C" void port_log_drain(void) { fflush(stdout); fflush(stderr); }

static int version()
{
    printf("infamous_join %s\n", cs_build_id());
#ifdef COOP_HAVE_FFMPEG
    printf("libavcodec %s, %s\n", av_version_info(), avcodec_license());
    printf("libavcodec configuration: %s\n", avcodec_configuration());
#else
    printf("libavcodec: none (no picture)\n");
#endif
#ifdef COOP_HAVE_OPUS
    printf("%s, BSD-3-Clause\n", opus_get_version_string());
#else
    printf("opus: none (no sound)\n");
#endif
    SDL_version v; SDL_GetVersion(&v);
    printf("SDL %u.%u.%u, zlib licence\n", v.major, v.minor, v.patch);
    return 0;
}

int main(int argc, char** argv)
{
    SDL_SetMainReady();
    const char* addr = getenv("PS3RECOMP_COOP_JOIN");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version") || !strcmp(argv[i], "-v")) return version();
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: %s [host ip[:port][#CODE]] [--code CODE]\n"
                   "  The host's Online panel shows its address and code (Copiar gives both).\n"
                   "  With no address the window opens its panel to type them.\n", argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "--join") && i + 1 < argc) { addr = argv[++i]; continue; }
        if (!strncmp(argv[i], "--join=", 7)) { addr = argv[i] + 7; continue; }
        if (!strcmp(argv[i], "--code")) { i++; continue; }
        if (!strncmp(argv[i], "--code=", 7)) continue;
        if (argv[i][0] != '-') addr = argv[i];
    }
    return port_coop_join_main(argc, argv, addr ? addr : "");
}
