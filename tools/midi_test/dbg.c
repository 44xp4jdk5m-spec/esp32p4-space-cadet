#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include "sc_synth.h"
#define RATE 48000
int main(int argc, char** argv)
{
	int h = sc_synth_load(argc > 1 ? argv[1] : "../../spiffs/PINBALL.MID", RATE);
	if (h < 0) return 1;
	sc_synth_set_volume(100);
	sc_synth_play(h, argc > 2 ? atoi(argv[2]) : 1);
	static int32_t l[512], r[512];
	int chans[32];
	int32_t envs[32];
	for (int b = 0; b < 20 * RATE / 512; b++)
	{
		memset(l, 0, sizeof l);
		memset(r, 0, sizeof r);
		sc_synth_mix(l, r, 512);
		if (b % 40 == 0)
		{
			sc_synth_debug(chans, envs, 32);
			printf("t=%5.2fs n=%2d :", b * 512.0 / RATE, sc_synth_active_voices());
			for (int i = 0; i < 32 && chans[i] >= 0; i++)
			{
				const int v = chans[i];
				printf(" c%d/n%d/s%d/%d%%", (v & 0xFF) + 1, (v >> 8) & 0xFF,
				       (v >> 16) & 0xFF, (int)(envs[i] * 100.0 / (1 << 30)));
			}
		}
	}
	return 0;
}
