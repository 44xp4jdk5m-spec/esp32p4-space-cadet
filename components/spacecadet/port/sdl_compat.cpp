#include "sdl_compat.h"
#include "sc_synth.h"

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "sc_port.h"

static const char *TAG = "sdl_compat";
static char s_error[128];
static char s_hints[4][2][32];
static int s_hint_count;

Uint32 SDL_GetTicks(void)
{
	return sc_port_millis();
}

Uint32 SDL_GetPerformanceCounter(void)
{
	return (Uint32)(esp_timer_get_time());
}

Uint32 SDL_GetPerformanceFrequency(void)
{
	return 1000000u;
}

void SDL_Delay(Uint32 ms)
{
	sc_port_delay_ms(ms);
}

const char *SDL_GetError(void) { return s_error; }
void SDL_ClearError(void) { s_error[0] = 0; }

void *SDL_malloc(size_t size) { return malloc(size); }
void *SDL_calloc(size_t n, size_t size) { return calloc(n, size); }
void *SDL_realloc(void *p, size_t size) { return realloc(p, size); }
void SDL_free(void *p) { free(p); }

int SDL_SetHint(const char *name, const char *value)
{
	if (s_hint_count < 4 && name)
	{
		strncpy(s_hints[s_hint_count][0], name, 31);
		strncpy(s_hints[s_hint_count][1], value ? value : "", 31);
		s_hint_count++;
	}
	return 1;
}

const char *SDL_GetHint(const char *name)
{
	for (int i = 0; i < s_hint_count; i++)
	{
		if (name && strcmp(s_hints[i][0], name) == 0)
			return s_hints[i][1];
	}
	return NULL;
}

int SDL_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *message,
                             SDL_Window *window)
{
	(void)window;
	ESP_LOGE(TAG, "%s: %s", title ? title : "", message ? message : "");
	return 0;
}

void SDL_SetMainReady(void) {}

int SDL_GetRendererOutputSize(SDL_Renderer *r, int *w, int *h)
{
	(void)r;
	if (w) *w = SC_WIN_W;
	if (h) *h = SC_WIN_H;
	return 0;
}

int SDL_GetWindowSize(SDL_Window *w, int *width, int *height)
{
	(void)w;
	if (width) *width = SC_WIN_W;
	if (height) *height = SC_WIN_H;
	return 0;
}

int SDL_SetWindowSize(SDL_Window *w, int width, int height) { (void)w; (void)width; (void)height; return 0; }
int SDL_SetWindowFullscreen(SDL_Window *w, Uint32 flags) { (void)w; (void)flags; return 0; }
void SDL_ShowWindow(SDL_Window *w) { (void)w; }
void SDL_SetWindowTitle(SDL_Window *w, const char *title) { (void)w; (void)title; }
int SDL_GetMouseState(int *x, int *y) { if (x) *x = 0; if (y) *y = 0; return 0; }
int SDL_CaptureMouse(int enabled) { (void)enabled; return 0; }
void SDL_SetWindowGrab(SDL_Window *w, int grabbed) { (void)w; (void)grabbed; }
void SDL_WarpMouseInWindow(SDL_Window *w, int x, int y) { (void)w; (void)x; (void)y; }
SDL_Cursor *SDL_CreateSystemCursor(int id) { (void)id; return NULL; }
void SDL_SetCursor(SDL_Cursor *c) { (void)c; }
void SDL_FreeCursor(SDL_Cursor *c) { (void)c; }
int SDL_ShowCursor(int toggle) { (void)toggle; return 0; }
int SDL_OpenURL(const char *url) { (void)url; return -1; }

SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 format, int access,
                               int w, int h)
{
	(void)r; (void)format; (void)access; (void)w; (void)h;
	return NULL;
}
void SDL_DestroyTexture(SDL_Texture *t) { (void)t; }
int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *rect, const void *pixels, int pitch)
{
	(void)t; (void)rect; (void)pixels; (void)pitch;
	return -1;
}
int SDL_LockTexture(SDL_Texture *t, const SDL_Rect *rect, void **pixels, int *pitch)
{
	(void)t; (void)rect; (void)pixels; (void)pitch;
	return -1;
}
void SDL_UnlockTexture(SDL_Texture *t) { (void)t; }
int SDL_SetTextureBlendMode(SDL_Texture *t, int mode) { (void)t; (void)mode; return 0; }
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *src, const SDL_Rect *dst)
{
	(void)r; (void)t; (void)src; (void)dst;
	return -1;
}
int SDL_RenderCopyF(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *src, const SDL_FRect *dst)
{
	(void)r; (void)t; (void)src; (void)dst;
	return -1;
}

/* ---------------------------- SDL_mixer ------------------------------- */
const int MIX_INIT_MID_Proxy = MIX_INIT_MID;

#define SC_OUT_RATE     48000
#define SC_MIX_BLOCK    512
#define SC_MAX_CHANNELS 32

struct ScMixChannel
{
	Mix_Chunk* chunk;
	double pos;      /* fractional frame position */
	bool playing;
	bool paused;
	Uint8 volume;    /* 0..128 per-channel */
	float panL, panR;
};

static ScMixChannel s_channels[SC_MAX_CHANNELS];
static int s_num_channels = 8;
static int s_master_volume = MIX_MAX_VOLUME;
static bool s_audio_open;
static SemaphoreHandle_t s_mix_mutex;
static TaskHandle_t s_mix_task;

static inline Sint16 sc_clip16(int32_t v)
{
	return (Sint16)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
}

static void mix_block(int16_t* out, int frames)
{
	int32_t accL[SC_MIX_BLOCK];
	int32_t accR[SC_MIX_BLOCK];
	memset(accL, 0, sizeof accL);
	memset(accR, 0, sizeof accR);

	for (int ci = 0; ci < s_num_channels; ci++)
	{
		ScMixChannel& ch = s_channels[ci];
		if (!ch.playing || ch.paused || !ch.chunk)
			continue;

		const Mix_Chunk* c = ch.chunk;
		const int16_t* src = reinterpret_cast<const int16_t*>(c->abuf);
		const double step = static_cast<double>(c->freq) / static_cast<double>(SC_OUT_RATE);
		const float vol = (ch.volume / 128.0f) * (c->volume / 128.0f) *
		                  (s_master_volume / 128.0f);
		const float gainL = vol * ch.panL;
		const float gainR = vol * ch.panR;
		double pos = ch.pos;

		for (int i = 0; i < frames; i++)
		{
			if (pos >= c->frames)
			{
				ch.playing = false;
				break;
			}

			const int i0 = static_cast<int>(pos);
			const int i1 = (i0 + 1 < c->frames) ? i0 + 1 : i0;
			const float frac = static_cast<float>(pos - i0);

			if (c->channels == 2)
			{
				const float l0 = src[i0 * 2], l1 = src[i1 * 2];
				const float r0 = src[i0 * 2 + 1], r1 = src[i1 * 2 + 1];
				accL[i] += static_cast<int32_t>((l0 + (l1 - l0) * frac) * gainL);
				accR[i] += static_cast<int32_t>((r0 + (r1 - r0) * frac) * gainR);
			}
			else
			{
				const float s0 = src[i0], s1 = src[i1];
				const float s = s0 + (s1 - s0) * frac;
				accL[i] += static_cast<int32_t>(s * gainL);
				accR[i] += static_cast<int32_t>(s * gainR);
			}

			pos += step;
		}

		ch.pos = pos;
		if (ch.pos >= c->frames)
			ch.playing = false;
	}

	/* Background music (MIDI) is rendered into the same accumulators. */
	sc_synth_mix(accL, accR, frames);

	for (int i = 0; i < frames; i++)
	{
		out[i * 2] = sc_clip16(accL[i]);
		out[i * 2 + 1] = sc_clip16(accR[i]);
	}
}

static void audio_task(void* arg)
{
	(void)arg;
	static int16_t buf[SC_MIX_BLOCK * 2];

	while (true)
	{
		xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
		mix_block(buf, SC_MIX_BLOCK);
		xSemaphoreGiveRecursive(s_mix_mutex);

		/* Blocking write paces the mixer at 48 kHz stereo. */
		sc_audio_write(buf, sizeof buf);
	}
}

int Mix_Init(int flags) { (void)flags; return 0; }

void Mix_Quit(void) {}

int Mix_OpenAudio(int freq, Uint16 format, int channels, int chunksize)
{
	(void)format;
	(void)channels;
	(void)chunksize;

	if (s_audio_open)
		return 0;
	if (freq != SC_OUT_RATE)
		ESP_LOGW(TAG, "mixer output is fixed at %d Hz (requested %d)", SC_OUT_RATE, freq);

	if (sc_audio_init() != ESP_OK)
	{
		ESP_LOGE(TAG, "audio init failed");
		return -1;
	}

	s_mix_mutex = xSemaphoreCreateRecursiveMutex();
	if (!s_mix_mutex)
		return -1;

	for (auto& ch : s_channels)
	{
		ch = {};
		ch.volume = MIX_MAX_VOLUME;
		ch.panL = ch.panR = 0.7071f;
	}

	/* Mixer runs on core 1, the engine task is on core 0. */
	if (xTaskCreatePinnedToCore(audio_task, "sc_mix", 6144, NULL, 4, &s_mix_task, 1) != pdPASS)
	{
		ESP_LOGE(TAG, "mixer task create failed");
		return -1;
	}

	s_audio_open = true;
	ESP_LOGI(TAG, "mixer ready: %d Hz S16 stereo, %d channels", SC_OUT_RATE, s_num_channels);
	return 0;
}

void Mix_CloseAudio(void)
{
	if (s_mix_task)
	{
		vTaskDelete(s_mix_task);
		s_mix_task = NULL;
	}
	s_audio_open = false;
}

int Mix_AllocateChannels(int num)
{
	if (num < 1) num = 1;
	if (num > SC_MAX_CHANNELS) num = SC_MAX_CHANNELS;

	if (s_mix_mutex) xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	s_num_channels = num;
	if (s_mix_mutex) xSemaphoreGiveRecursive(s_mix_mutex);
	return num;
}

/* Minimal RIFF/WAVE PCM loader; 8-bit is expanded to 16-bit. */
Mix_Chunk* Mix_LoadWAV(const char* file)
{
	FILE* f = fopen(file, "rb");
	if (!f)
	{
		ESP_LOGW(TAG, "open %s failed", file);
		return NULL;
	}

	char riff[12];
	if (fread(riff, 1, 12, f) != 12 || memcmp(riff, "RIFF", 4) != 0 ||
	    memcmp(riff + 8, "WAVE", 4) != 0)
	{
		fclose(f);
		return NULL;
	}

	uint16_t fmt = 0, channels = 0, bits = 0;
	uint32_t rate = 0, data_size = 0;
	long data_pos = 0;
	bool have_fmt = false;

	while (true)
	{
		char id[4];
		uint32_t size;
		if (fread(id, 1, 4, f) != 4 || fread(&size, 1, 4, f) != 4)
			break;

		if (memcmp(id, "fmt ", 4) == 0 && size >= 16)
		{
			uint8_t b[16];
			if (fread(b, 1, 16, f) != 16)
				break;
			fmt = (uint16_t)(b[0] | (b[1] << 8));
			channels = (uint16_t)(b[2] | (b[3] << 8));
			rate = (uint32_t)(b[4] | (b[5] << 8) | (b[6] << 16) | (b[7] << 24));
			bits = (uint16_t)(b[14] | (b[15] << 8));
			have_fmt = true;
			if (size > 16)
				fseek(f, size - 16, SEEK_CUR);
		}
		else if (memcmp(id, "data", 4) == 0)
		{
			data_pos = ftell(f);
			data_size = size;
			break;
		}
		else
		{
			fseek(f, size + (size & 1), SEEK_CUR);
		}
	}

	if (!have_fmt || data_pos == 0 || (fmt != 1 && fmt != 0xFFFE) ||
	    (channels != 1 && channels != 2) || (bits != 8 && bits != 16))
	{
		ESP_LOGW(TAG, "%s unsupported (fmt=%u ch=%u bits=%u)", file, fmt, channels, bits);
		fclose(f);
		return NULL;
	}

	const int bytes_per_sample = bits / 8;
	const int frames = data_size / (channels * bytes_per_sample);

	auto* chunk = static_cast<Mix_Chunk*>(calloc(1, sizeof(Mix_Chunk)));
	if (!chunk)
	{
		fclose(f);
		return NULL;
	}

	chunk->alen = (Uint32)(frames * channels * 2);
	chunk->abuf = static_cast<Uint8*>(heap_caps_malloc(chunk->alen, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
	if (!chunk->abuf)
	{
		free(chunk);
		fclose(f);
		return NULL;
	}

	chunk->freq = (int)rate;
	chunk->channels = channels;
	chunk->frames = frames;
	chunk->volume = MIX_MAX_VOLUME;
	chunk->allocated = 1;

	fseek(f, data_pos, SEEK_SET);
	int16_t* dst = reinterpret_cast<int16_t*>(chunk->abuf);

	if (bits == 16)
	{
		size_t got = fread(dst, 1, chunk->alen, f);
		if (got < chunk->alen)
			chunk->alen = (Uint32)got;
	}
	else
	{
		uint8_t tmp[1024];
		size_t total = 0;
		const size_t want = (size_t)frames * channels;
		while (total < want)
		{
			size_t n = fread(tmp, 1, sizeof tmp, f);
			if (n == 0)
				break;
			for (size_t i = 0; i < n && total < want; i++, total++)
				dst[total] = (int16_t)((tmp[i] - 128) << 8);
		}
	}

	fclose(f);
	ESP_LOGI(TAG, "loaded %s: %d Hz, %d ch, %d frames", file, chunk->freq,
	         chunk->channels, chunk->frames);
	return chunk;
}

void Mix_FreeChunk(Mix_Chunk* chunk)
{
	if (!chunk)
		return;
	if (chunk->abuf)
		heap_caps_free(chunk->abuf);
	free(chunk);
}

int Mix_PlayChannel(int channel, Mix_Chunk* chunk, int loops)
{
	(void)loops;
	if (!chunk || !s_audio_open || !s_mix_mutex)
		return -1;

	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);

	if (channel < 0)
	{
		channel = -1;
		for (int i = 0; i < s_num_channels; i++)
		{
			if (!s_channels[i].playing)
			{
				channel = i;
				break;
			}
		}
	}

	if (channel >= 0 && channel < s_num_channels)
	{
		s_channels[channel].chunk = chunk;
		s_channels[channel].pos = 0;
		s_channels[channel].playing = true;
		s_channels[channel].paused = false;
		s_channels[channel].panL = s_channels[channel].panR = 0.7071f;
	}
	else
	{
		channel = -1;
	}

	xSemaphoreGiveRecursive(s_mix_mutex);
	return channel;
}

int Mix_Playing(int channel)
{
	if (!s_mix_mutex)
		return 0;
	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	int count = 0;
	for (int i = 0; i < s_num_channels; i++)
	{
		if (channel < 0 || i == channel)
		{
			if (s_channels[i].playing)
				count++;
		}
	}
	xSemaphoreGiveRecursive(s_mix_mutex);
	return count;
}

int Mix_HaltChannel(int channel)
{
	if (!s_mix_mutex)
		return 0;
	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	for (int i = 0; i < s_num_channels; i++)
	{
		if (channel < 0 || i == channel)
			s_channels[i].playing = false;
	}
	xSemaphoreGiveRecursive(s_mix_mutex);
	return 0;
}

int Mix_Pause(int channel)
{
	if (!s_mix_mutex)
		return 0;
	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	for (int i = 0; i < s_num_channels; i++)
		if (channel < 0 || i == channel)
			s_channels[i].paused = true;
	xSemaphoreGiveRecursive(s_mix_mutex);
	return 0;
}

int Mix_Resume(int channel)
{
	if (!s_mix_mutex)
		return 0;
	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	for (int i = 0; i < s_num_channels; i++)
		if (channel < 0 || i == channel)
			s_channels[i].paused = false;
	xSemaphoreGiveRecursive(s_mix_mutex);
	return 0;
}

int Mix_Volume(int channel, int volume)
{
	if (volume < 0)
	{
		return (channel < 0) ? s_master_volume : MIX_MAX_VOLUME;
	}
	if (volume > MIX_MAX_VOLUME)
		volume = MIX_MAX_VOLUME;

	if (!s_mix_mutex)
	{
		s_master_volume = volume;
		return volume;
	}

	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	if (channel < 0)
	{
		s_master_volume = volume;
	}
	else if (channel < s_num_channels)
	{
		s_channels[channel].volume = (Uint8)volume;
	}
	xSemaphoreGiveRecursive(s_mix_mutex);
	return volume;
}

int Mix_SetPosition(int channel, Sint16 angle, Uint8 distance)
{
	if (!s_mix_mutex || channel < 0 || channel >= s_num_channels)
		return 0;

	float a = angle * (float)M_PI / 180.0f;
	float x = sinf(a); /* -1 left .. +1 right */
	float att = 1.0f - (distance / 255.0f) * 0.75f;
	float gain_l = att * sqrtf((1.0f - x) * 0.5f);
	float gain_r = att * sqrtf((1.0f + x) * 0.5f);

	xSemaphoreTakeRecursive(s_mix_mutex, portMAX_DELAY);
	s_channels[channel].panL = gain_l;
	s_channels[channel].panR = gain_r;
	xSemaphoreGiveRecursive(s_mix_mutex);
	return 0;
}

/* Music is provided by sc_synth.c (SMF parser + wavetable synth). */
Mix_Music* Mix_LoadMUS_RW(struct SDL_RWops* rw, int freesrc)
{
	(void)rw; (void)freesrc;
	return NULL; /* the port loads .MID by path through sc_synth_load() */
}

int Mix_PlayMusic(Mix_Music* music, int loops)
{
	int id = sc_mix_music_id(music);
	if (id < 0)
		return -1;
	sc_synth_play(id, loops);
	return 0;
}

int Mix_VolumeMusic(int volume)
{
	sc_synth_set_volume(volume);
	return volume;
}

int Mix_HaltMusic(void)
{
	sc_synth_halt();
	return 0;
}

void Mix_FreeMusic(Mix_Music* music)
{
	int id = sc_mix_music_id(music);
	if (id >= 0)
		sc_synth_free(id);
}
