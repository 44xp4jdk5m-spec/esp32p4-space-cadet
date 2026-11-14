#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One glyph of an 8-bit alpha atlas.  `ox`/`oy` are relative to the pen
 * position / top of the text line, `adv` is the advance width in pixels. */
typedef struct {
    uint8_t w, h;
    int8_t  ox, oy;
    uint8_t adv;
    uint16_t off;
} xp_glyph_t;

typedef struct {
    const xp_glyph_t *glyphs; /* ASCII 32..126 */
    const uint8_t    *data;   /* 8-bit coverage */
    int8_t  ascent;
    int8_t  descent;
    uint8_t line_h;
    uint8_t px;
} xp_font_t;

extern const xp_font_t xp_font_ui;
extern const xp_font_t xp_font_ui_sm;
extern const xp_font_t xp_font_title;

#ifdef __cplusplus
}
#endif
