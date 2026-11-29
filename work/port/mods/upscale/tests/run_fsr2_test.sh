#!/bin/sh
# Builds and runs the FSR 2 / FSR 3.1 / FSR 4 test (fsr2_test.cpp) on this machine's GPU.
#   sh run_fsr2_test.sh [fsr2|fsr3|fsr4]      (default fsr2)
#   FSR2_TEST_PPM=<file> also writes the upscaler's output.
set -eu
cd "$(dirname "$0")"
M=..
V=${PS3RECOMP_DIR:-$HOME/tools/ps3recomp-infamous}/libs/video
out=$(mktemp -d "${TMPDIR:-/tmp}/fsr2_test.XXXXXX")
trap 'rm -rf "$out"' EXIT
F="-include $M/upscale_fsr2_compat.h -I$M -I$M/third_party/fsr2 -I$M/third_party/fsr2/vk -I$M/third_party/fsr2/vk/shaders"
c++ -std=c++17 -O2 -w $F -c $M/third_party/fsr2/ffx_fsr2.cpp -o "$out/a.o"
c++ -std=c++17 -O2 -w $F -c $M/third_party/fsr2/vk/ffx_fsr2_vk.cpp -o "$out/b.o"
c++ -std=c++17 -O2 -Wall $F -I$V -c $M/upscale_fsr2.cpp -o "$out/c.o"
S=$M/third_party/ffx_sdk/sdk
F3="-include $M/upscale_fsr3_compat.h -I$M -I$S/include -I$S/src/shared -I$S/src/components -I$S/src/backends/shared -I$S/src/backends/vk"
n=0
for f in $S/src/backends/vk/ffx_vk.cpp $S/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp $S/src/shared/ffx_message.cpp \
         $S/src/shared/ffx_object_management.cpp $S/src/shared/ffx_breadcrumbs_list.cpp $M/upscale_fsr3.cpp; do
    n=$((n + 1)); c++ -std=c++17 -O2 -w $F3 -c "$f" -o "$out/f3_$n.o"
done
c++ -std=c++17 -O2 -Wall -I$M -I$V -c $M/upscale_fsr4.cpp -o "$out/f4.o"
c++ -std=c++17 -O2 -Wall -I$M -I$V -c fsr2_test.cpp -o "$out/t.o"
c++ -o "$out/fsr2_test" "$out/t.o" "$out/a.o" "$out/b.o" "$out/c.o" "$out"/f3_*.o "$out/f4.o" -ldl -lpthread
"$out/fsr2_test" "${1:-fsr2}"
