/* Host test: render PINBALL.MID through sc_synth.c into a WAV file so the
 * parser + synth can be validated without the board.
 *
 *   ./run.sh ../../spiffs/PINBALL.MID out/music.wav 20
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "sc_synth.h"

#define RATE 48000

static void put32(FILE* f, uint32_t v)
{
	fwrite(&v, 4, 1, f);
}
static void put16(FILE* f, uint16_t v)
{
	fwrite(&v, 2, 1, f);
}

int main(int argc, char** argv)
{
	const char* path = argc > 1 ? argv[1] : "../../spiffs/PINBALL.MID";
	const char* out = argc > 2 ? argv[2] : "music.wav";
	const int seconds = argc > 3 ? atoi(argv[3]) : 20;

	int h = sc_synth_load(path, RATE);
	if (h < 0)
	{
		printf("load failed\n");
		return 1;
	}
	printf("handle %d\n", h);

	sc_synth_set_volume(100);
	sc_synth_play(h, 1);

	FILE* f = fopen(out, "wb");
	fwrite("RIFF", 1, 4, f);
	put32(f, 36 + seconds * RATE * 4);
	fwrite("WAVEfmt ", 1, 8, f);
	put32(f, 16);
	put16(f, 1);
	put16(f, 2);
	put32(f, RATE);
	put32(f, RATE * 4);
	put16(f, 4);
	put16(f, 16);
	fwrite("data", 1, 4, f);
	put32(f, seconds * RATE * 4);

	static int32_t l[512], r[512];
	int16_t buf[1024];
	double sum = 0;
	int peak = 0;
	int blocks = seconds * RATE / 512;
	int vmax = 0, vsum = 0;
	for (int b = 0; b < blocks; b++)
	{
		memset(l, 0, sizeof l);
		memset(r, 0, sizeof r);
		sc_synth_mix(l, r, 512);
		{
			const int v = sc_synth_active_voices();
			if (v > vmax)
				vmax = v;
			vsum += v;
			if ((b % (RATE / 512)) == 0)
				printf("  t=%3ds voices=%d\n", b * 512 / RATE, v);
		}
		for (int i = 0; i < 512; i++)
		{
			int32_t a = l[i] > 32767 ? 32767 : (l[i] < -32768 ? -32768 : l[i]);
			int32_t bb = r[i] > 32767 ? 32767 : (r[i] < -32768 ? -32768 : r[i]);
			buf[i * 2] = (int16_t)a;
			buf[i * 2 + 1] = (int16_t)bb;
			sum += (double)a * a;
			if (abs(a) > peak)
				peak = abs(a);
		}
		fwrite(buf, 4, 512, f);
	}
	fclose(f);
	printf("wrote %s: rms=%.0f peak=%d voices avg=%.1f max=%d playing=%d\n", out,
	       sqrt(sum / (blocks * 512.0)), peak, (double)vsum / blocks, vmax,
	       (int)sc_synth_playing());
	return 0;
}
