#!/bin/sh
# Builds and runs the motion-vector test (mv_test.c) on this machine's GPU.
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -O2 -Wall -Wextra -o "$out/mv_test" mv_test.c -ldl -lm
"$out/mv_test"
