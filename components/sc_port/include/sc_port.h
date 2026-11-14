#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Physical panel (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B) */
#define SC_PANEL_W 1024
#define SC_PANEL_H 600

/* Logical Space Cadet frame (Full Tilt! 600x416 table) */
#define SC_GAME_W 600
#define SC_GAME_H 416

/* Game window placement, PPA-scaled 1.25x -> 750x520 inside the 1024x600 panel.
 * The 70 px above the viewport hold the Windows XP caption bar (34 px) and
 * menu bar (25 px) plus the 5 px window frame, see sc_xpui.cpp. */
#define SC_WIN_SCALE 1.25f
#define SC_WIN_W     750
#define SC_WIN_H     520
#define SC_WIN_X     136 /* even offset, PPA block alignment */
#define SC_WIN_Y     70

typedef enum {
    SC_ZONE_LEFT = 0,    /* left flipper  */
    SC_ZONE_RIGHT,       /* right flipper */
    SC_ZONE_PLUNGER,     /* "space" / plunger */
    SC_ZONE_COUNT
} sc_zone_t;

typedef void (*sc_input_cb_t)(sc_zone_t zone, bool down);

/** Bring up board display, touch and SPIFFS. */
esp_err_t sc_port_init(void);

/** Register the callback invoked from the touch task (zone press/release). */
void sc_port_set_input_cb(sc_input_cb_t cb);

/**
 * Present one logical frame.
 * @param argb8888  SC_GAME_W * SC_GAME_H pixels, ARGB8888 (B,G,R,A bytes)
 *                  PPA scales it into the current DPI frame buffer.
 */
esp_err_t sc_port_present(const void *argb8888, int w, int h);

/* ---- audio (ES8311 + I2S) ------------------------------------------- */
esp_err_t sc_audio_init(void);
esp_err_t sc_audio_write(const void *data, int bytes);
void sc_audio_set_volume(int percent);

/* Cached SPIFFS existence check (WAV probing on a 16 MB SPIFFS is slow). */
bool sc_port_file_exists(const char *path);

/* Resolve a requested path to the real SPIFFS path by base name (the sound
 * files may live in a subfolder). Returns `out` (or `path` on failure). */
const char *sc_port_resolve_path(const char *path, char *out, size_t out_len);

/** Milliseconds since boot (monotonic). */
uint32_t sc_port_millis(void);
void sc_port_delay_ms(uint32_t ms);

/** Raw panel handle accessors (used by the engine PresentVScreen hook). */
void *sc_port_panel_handle(void);

/* ---- window chrome (XP shell) ----------------------------------------- */
/** Number of DPI frame buffers (RGB565, 1024x600, internal RAM). */
int sc_port_fb_count(void);
/** Pixel pointer of frame buffer `index` (may be NULL). */
uint16_t *sc_port_fb_at(int index);

/**
 * Overlay painter, called for the frame buffer of the frame that is about to
 * be flipped, i.e. after the PPA wrote the game viewport.  Only the chrome
 * that changes (menu bar, popups) needs to be blasted here, which keeps the
 * static window frame free of cost.
 */
typedef void (*sc_overlay_cb_t)(uint16_t *fb, int w, int h, void *ctx);
void sc_port_set_overlay_cb(sc_overlay_cb_t cb, void *ctx);

/** Paint callback for one-shot chrome composition into every frame buffer. */
typedef void (*sc_paint_cb_t)(uint16_t *fb, int w, int h, void *ctx);
void sc_port_paint_all(sc_paint_cb_t cb, void *ctx);

/**
 * Copy one RGB565 rectangle into *every* frame buffer (no per-frame cost).
 * Used for chrome that changes rarely, e.g. the menu bar highlight.
 */
void sc_port_blit_all(int x, int y, int w, int h, const uint16_t *src);

/** UI touch hook (panel coordinates). Return true when the UI consumed it. */
typedef bool (*sc_ui_touch_cb_t)(int x, int y, bool down, bool move);
void sc_port_set_ui_touch_cb(sc_ui_touch_cb_t cb);

#ifdef __cplusplus
}
#endif
