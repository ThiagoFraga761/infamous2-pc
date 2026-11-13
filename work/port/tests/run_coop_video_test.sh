#!/bin/sh
# Builds and runs the adaptive-rate unit test (no FFmpeg), the video loopback test (coop_video.c
# without the renderer and the SDL window) and the audio test (coop_audio.c, needs libopus).
# Needs pkg-config and FFmpeg's libavcodec/libavutil for the loopback. Output goes to a private
# temp dir. PS3RECOMP_COOP_VENC=libx264 forces the software encoder.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
extra=""
case "$(uname -s)" in MINGW*|MSYS*) extra="-lws2_32" ;; esac
cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -DCV_STANDALONE -DCV_NO_PRESENTER \
   "$here/coop_abr_test.c" "$here/../coop_video.c" "$here/../coop_auth.c" -o "$out/coop_abr_test" -lm $extra
"$out/coop_abr_test"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -DCV_STANDALONE -DCV_NO_PRESENTER -DCOOP_HAVE_FFMPEG=1 \
   $(pkg-config --cflags libavcodec libavutil) \
   "$here/coop_video_test.c" "$here/../coop_video.c" "$here/../coop_auth.c" -o "$out/coop_video_test" \
   $(pkg-config --libs libavcodec libavutil) -lm $extra
"$out/coop_video_test"
if pkg-config --exists opus; then
    cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -DCV_STANDALONE -DCV_NO_PRESENTER -DCA_NO_DEVICE \
       -DCOOP_HAVE_FFMPEG=1 -DCOOP_HAVE_OPUS=1 $(pkg-config --cflags libavcodec libavutil opus) \
       "$here/coop_audio_test.c" "$here/../coop_audio.c" "$here/../coop_video.c" "$here/../coop_auth.c" \
       -o "$out/coop_audio_test" $(pkg-config --libs libavcodec libavutil opus) -lm $extra
    "$out/coop_audio_test"
else
    echo "coop_audio_test: skipped (no libopus: pkg-config opus)"
fi
