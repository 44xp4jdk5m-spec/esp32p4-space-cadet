#!/bin/sh
# Build + run the host preview of the XP window chrome.
#   ./run.sh options out.bmp
set -e
cd "$(dirname "$0")"
ROOT=../..
mkdir -p out
g++ -std=gnu++17 -O2 -Wall -Wno-unused-parameter \
    -I stub -I "$ROOT/components/sc_port/include" -I "$ROOT/components/spacecadet/port" \
    preview.cpp "$ROOT/components/spacecadet/port/sc_xpui.cpp" \
    "$ROOT/components/spacecadet/port/xp_font.c" \
    -o out/preview -lm
./out/preview "${1:-chrome}" "out/${1:-chrome}.bmp"
