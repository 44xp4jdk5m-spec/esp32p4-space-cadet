/*
 * Tiny General-MIDI-ish wavetable synth used for the pinball background music.
 *
 * The desktop game plays PINBALL.MID through SDL_mixer / the Windows synth.
 * There is no hardware MIDI on the ESP32-P4, so this module parses the
 * Standard MIDI File once, converts it to a sample-accurate event list and
 * renders it with a small fixed-point wavetable synthesiser (4 timbres,
 * 24 voices, ADSR-ish envelopes) straight into the existing SDL_mixer block.
 *
 * Cost is roughly 0.3 ms per 512 frame block with ~10 voices, i.e. well under
 * 5 % of one core at 48 kHz.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Parse a .MID file. Returns a non-negative handle, or -1 on failure. */
int sc_synth_load(const char *path, int out_rate);
void sc_synth_free(int handle);

/** Start (loops < 0 = forever). Stops whatever was playing. */
void sc_synth_play(int handle, int loops);
void sc_synth_halt(void);
void sc_synth_set_volume(int volume /* 0..128 */);

bool sc_synth_playing(void);

/** Number of sounding voices (diagnostics). */
int sc_synth_active_voices(void);
/** Per-voice channel/env dump (diagnostics). */
void sc_synth_debug(int *chans, int32_t *envs, int max);

/** Add the music into the mixer's int32 accumulators (stereo, `frames` each). */
void sc_synth_mix(int32_t *acc_l, int32_t *acc_r, int frames);

#ifdef __cplusplus
}
#endif
