#!/bin/sh
# Builds and runs the FSR 2 test (fsr2_test.cpp) on this machine's GPU.
#   FSR2_TEST_PPM=<file> also writes FSR 2's output.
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
c++ -std=c++17 -O2 -Wall -I$M -I$V -c fsr2_test.cpp -o "$out/t.o"
c++ -o "$out/fsr2_test" "$out/t.o" "$out/a.o" "$out/b.o" "$out/c.o" -ldl
"$out/fsr2_test"
