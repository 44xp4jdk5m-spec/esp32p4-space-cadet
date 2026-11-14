#!/bin/sh
# Render the game music through the on-device MIDI synth (host build).
set -e
cd "$(dirname "$0")"
ROOT=../..
mkdir -p out
gcc -std=gnu11 -O2 -Wall -Wno-unused-parameter \
    -I ../xp_preview/stub -I "$ROOT/components/spacecadet/port" \
    test.c "$ROOT/components/spacecadet/port/sc_synth.c" \
    -o out/midi_test -lm
./out/midi_test "$@"
