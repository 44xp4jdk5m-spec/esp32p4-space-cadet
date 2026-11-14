/*
 * Minimal SDL2 / SDL_mixer compatibility layer used by the ported engine.
 *
 * Only the tiny surface the decompiled game needs is provided:
 *  - basic integer types, rectangles, opaque handles
 *  - timing (SDL_GetTicks / performance counter)
 *  - hints, message boxes, window stubs (the panel is fixed size)
 *  - SDL_mixer types + no-op entry points (audio is a follow-up step)
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t  Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int16_t  Sint16;
typedef int32_t  Sint32;

typedef struct SDL_Rect  { int x, y, w, h; } SDL_Rect;
typedef struct SDL_FRect { float x, y, w, h; } SDL_FRect;

typedef struct SDL_Window   SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture  SDL_Texture;
typedef struct SDL_Event    { Uint32 type; } SDL_Event;
typedef struct SDL_Cursor   SDL_Cursor;
typedef struct SDL_RWops    SDL_RWops;

#define SDL_MAIN_HANDLED
#define SDL_MESSAGEBOX_ERROR    0x00000010u
#define SDL_MESSAGEBOX_WARNING  0x00000020u
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x00001001u

/* Keyboard */
#define SDLK_SPACE   32
#define SDLK_PERIOD  46
#define SDLK_SLASH   47
#define SDLK_ESCAPE  27
#define SDLK_F2      0x4000003Bu
#define SDLK_F3      0x4000003Cu
#define SDLK_F4      0x4000003Du
#define SDLK_F5      0x4000003Eu
#define SDLK_F6      0x4000003Fu
#define SDLK_F8      0x40000041u
#define SDLK_F9      0x40000042u
#define SDLK_F12     0x40000045u
#define SDLK_UP      0x40000052u
#define SDLK_x       'x'
#define SDLK_z       'z'

/* Mouse buttons */
#define SDL_BUTTON_LEFT   1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT  3
#define SDL_BUTTON_X1     4
#define SDL_BUTTON_X2     5

/* Controller buttons */
#define SDL_CONTROLLER_BUTTON_A              0
#define SDL_CONTROLLER_BUTTON_B              1
#define SDL_CONTROLLER_BUTTON_X              2
#define SDL_CONTROLLER_BUTTON_Y              3
#define SDL_CONTROLLER_BUTTON_BACK           4
#define SDL_CONTROLLER_BUTTON_GUIDE          5
#define SDL_CONTROLLER_BUTTON_START          6
#define SDL_CONTROLLER_BUTTON_LEFTSTICK      7
#define SDL_CONTROLLER_BUTTON_RIGHTSTICK     8
#define SDL_CONTROLLER_BUTTON_LEFTSHOULDER   9
#define SDL_CONTROLLER_BUTTON_RIGHTSHOULDER 10
#define SDL_CONTROLLER_BUTTON_DPAD_UP       11
#define SDL_CONTROLLER_BUTTON_DPAD_DOWN     12
#define SDL_CONTROLLER_BUTTON_DPAD_LEFT     13
#define SDL_CONTROLLER_BUTTON_DPAD_RIGHT    14
#define SDL_CONTROLLER_BUTTON_MAX           21

#define SDL_PIXELFORMAT_ARGB8888 0x16362004u
#define SDL_PIXELFORMAT_BGRA32   0x16762004u
#define SDL_TEXTUREACCESS_STATIC     0
#define SDL_TEXTUREACCESS_STREAMING  1
#define SDL_BLENDMODE_NONE 0

#define SDL_HINT_RENDER_SCALE_QUALITY "SDL_RENDER_SCALE_QUALITY"

/* ---- timing ---------------------------------------------------------- */
Uint32 SDL_GetTicks(void);
Uint32 SDL_GetPerformanceCounter(void);
Uint32 SDL_GetPerformanceFrequency(void);
void   SDL_Delay(Uint32 ms);

/* ---- misc ------------------------------------------------------------ */
const char *SDL_GetError(void);
void        SDL_ClearError(void);
void       *SDL_malloc(size_t size);
void       *SDL_calloc(size_t n, size_t size);
void       *SDL_realloc(void *p, size_t size);
void        SDL_free(void *p);
int         SDL_SetHint(const char *name, const char *value);
const char *SDL_GetHint(const char *name);
int         SDL_ShowSimpleMessageBox(Uint32 flags, const char *title,
                                     const char *message, SDL_Window *window);
void        SDL_SetMainReady(void);

/* ---- window / renderer stubs ---------------------------------------- */
int SDL_GetRendererOutputSize(SDL_Renderer *r, int *w, int *h);
int SDL_GetWindowSize(SDL_Window *w, int *width, int *height);
int SDL_SetWindowSize(SDL_Window *w, int width, int height);
int SDL_SetWindowFullscreen(SDL_Window *w, Uint32 flags);
void SDL_ShowWindow(SDL_Window *w);
void SDL_SetWindowTitle(SDL_Window *w, const char *title);
int SDL_GetMouseState(int *x, int *y);
int SDL_CaptureMouse(int enabled);
void SDL_SetWindowGrab(SDL_Window *w, int grabbed);
void SDL_WarpMouseInWindow(SDL_Window *w, int x, int y);
SDL_Cursor *SDL_CreateSystemCursor(int id);
void SDL_SetCursor(SDL_Cursor *c);
void SDL_FreeCursor(SDL_Cursor *c);
int SDL_ShowCursor(int toggle);
int SDL_OpenURL(const char *url);

/* ---- textures (unused by the ESP port, kept for ABI of patched code) - */
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 format, int access,
                               int w, int h);
void SDL_DestroyTexture(SDL_Texture *t);
int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *rect, const void *pixels,
                      int pitch);
int SDL_LockTexture(SDL_Texture *t, const SDL_Rect *rect, void **pixels,
                    int *pitch);
void SDL_UnlockTexture(SDL_Texture *t);
int SDL_SetTextureBlendMode(SDL_Texture *t, int mode);
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *src,
                   const SDL_Rect *dst);
int SDL_RenderCopyF(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *src,
                    const SDL_FRect *dst);

/* ---- SDL_mixer ------------------------------------------------------- */
typedef struct Mix_Chunk {
    int allocated;
    Uint8 *abuf;      /* 16-bit signed interleaved PCM (converted at load) */
    Uint32 alen;      /* bytes */
    Uint8 volume;
    /* ESP32-P4 port extras */
    int freq;         /* source sample rate */
    int channels;     /* 1 or 2 */
    int frames;
} Mix_Chunk;

typedef struct Mix_Music Mix_Music;

/* ESP32-P4 port: Mix_Music* is a tagged sc_synth.c song id (see sc_midi.cpp). */
static inline Mix_Music *sc_mix_music_from_id(int id)
{
    return (Mix_Music *)(intptr_t)(id + 1);
}
static inline int sc_mix_music_id(Mix_Music *music)
{
    return music ? (int)((intptr_t)music - 1) : -1;
}

#define MIX_MAX_VOLUME 128
#define MIX_INIT_MID 0x00000002
#define MIX_INIT_FLUIDSYNTH 0x00000002

extern const int MIX_INIT_MID_Proxy;

int  Mix_Init(int flags);
void Mix_Quit(void);
int  Mix_OpenAudio(int freq, Uint16 format, int channels, int chunksize);
void Mix_CloseAudio(void);
int  Mix_AllocateChannels(int num);
Mix_Chunk *Mix_LoadWAV(const char *file);
void Mix_FreeChunk(Mix_Chunk *chunk);
int  Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops);
int  Mix_Playing(int channel);
int  Mix_HaltChannel(int channel);
int  Mix_Pause(int channel);
int  Mix_Resume(int channel);
int  Mix_Volume(int channel, int volume);
int  Mix_SetPosition(int channel, Sint16 angle, Uint8 distance);
Mix_Music *Mix_LoadMUS_RW(struct SDL_RWops *rw, int freesrc);
int  Mix_PlayMusic(Mix_Music *music, int loops);
int  Mix_VolumeMusic(int volume);
int  Mix_HaltMusic(void);
void Mix_FreeMusic(Mix_Music *music);

#ifdef __cplusplus
}
#endif
