/*
 * Windows XP (Luna) shell chrome for the Space Cadet port.
 *
 * The desktop build relies on Win32 for the caption bar and menu bar.  There
 * is no window manager here, so this file draws a pixel-accurate Luna window
 * around the 750x520 pinball viewport:  rounded blue caption bar with the
 * three caption buttons, the Game / Options / Help menu bar with underlined
 * accelerators, drop-down popups (check marks, sub-menus, separators) and a
 * small message box for Help / About.
 *
 * Design notes (fps first):
 *  - All static chrome (desktop, frame, caption, title) is composed ONCE into
 *    a scratch buffer and memcpy'd into the three DPI frame buffers.  The PPA
 *    only ever writes the viewport rectangle, so the chrome survives every
 *    flip and costs 0 us per frame.
 *  - Only the pieces that change (menu bar highlight, open popup) are blasted
 *    on top of the fresh frame in the overlay hook: ~38 KB + popup, i.e.
 *    well below 1 ms.
 *  - No LVGL.  An LVGL canvas large enough for a 1024x600 window would need a
 *    full-screen redraw + blend every frame (and its own frame buffer) which
 *    cannot co-exist with the zero-copy PPA flip at 60 fps.  LVGL is also not
 *    a dependency of this project yet, so the chrome is drawn directly.
 *
 * Metrics are the 96 dpi XP values scaled by 1.25 to match the PPA scale
 * (600x416 -> 750x520):  caption 27 -> 34 px, menu bar 20 -> 25 px,
 * caption buttons 21 -> 26 px, borders 3 -> 5 px.
 */
#include "pch.h"

#include "sc_xpui.h"

#include "options.h"
#include "pb.h"
#include "winmain.h"
#include "high_score.h"
#include "translations.h"
#include "fullscrn.h"

#include "sc_port.h"
#include "xp_font.h"

#include <math.h>
#include <string.h>

#include "esp_system.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char* TAG = "sc_xpui";

/* ------------------------------------------------------------- geometry -- */
enum
{
	WIN_L = SC_WIN_X - 5,
	WIN_R = SC_WIN_X + SC_WIN_W + 5,
	WIN_T = 6,
	WIN_B = SC_WIN_Y + SC_WIN_H + 5,
	BORDER = 5,
	CAP_T = WIN_T + BORDER,
	CAP_H = 34,
	CAP_B = CAP_T + CAP_H,
	MEN_T = CAP_B,
	MEN_H = 25,
	MEN_B = MEN_T + MEN_H,
	BTN = 26,
	BTN_GAP = 3,
};

static_assert(MEN_B == SC_WIN_Y, "menu bar must end exactly at the viewport");

/* --------------------------------------------------------------- colours -- */
static const uint8_t C_DESK_SKY_TOP[3] = { 32, 96, 160 };
static const uint8_t C_DESK_SKY_BOT[3] = { 150, 196, 232 };
static const uint8_t C_DESK_GRASS_TOP[3] = { 104, 168, 52 };
static const uint8_t C_DESK_GRASS_BOT[3] = { 32, 96, 24 };
static const uint8_t C_FACE[3] = { 236, 233, 216 };      /* #ECE9D8 */
static const uint8_t C_TEXT[3] = { 0, 0, 0 };
static const uint8_t C_TEXT_DIS[3] = { 128, 128, 128 };
static const uint8_t C_WHITE[3] = { 255, 255, 255 };
static const uint8_t C_HILITE[3] = { 49, 106, 197 };     /* #316AC5 */
static const uint8_t C_POPUP_BG[3] = { 255, 255, 255 };
static const uint8_t C_POPUP_EDGE[3] = { 154, 154, 154 };
static const uint8_t C_GUTTER[3] = { 241, 241, 241 };
static const uint8_t C_SEP[3] = { 215, 215, 215 };
static const uint8_t C_BTN_TOP[3] = { 155, 187, 250 };
static const uint8_t C_BTN_BOT[3] = { 48, 106, 244 };
static const uint8_t C_BTN_CLOSE_TOP[3] = { 240, 169, 151 };
static const uint8_t C_BTN_CLOSE_BOT[3] = { 196, 60, 27 };

static inline uint16_t c565(const uint8_t c[3])
{
	return (uint16_t)(((uint16_t)(c[0] & 0xF8) << 8) | ((uint16_t)(c[1] & 0xFC) << 3) |
	                  (c[2] >> 3));
}
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
	return (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3));
}

/* ----------------------------------------------------------------- canvas -- */
struct Cv
{
	uint16_t* p;
	int w, h;

	inline void put(int x, int y, uint16_t v) const
	{
		if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h)
			p[y * w + x] = v;
	}
	inline void fill(int x, int y, int cw, int ch, uint16_t v) const
	{
		int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
		int x1 = x + cw > w ? w : x + cw, y1 = y + ch > h ? h : y + ch;
		for (int yy = y0; yy < y1; yy++)
		{
			uint16_t* row = p + yy * w;
			for (int xx = x0; xx < x1; xx++)
				row[xx] = v;
		}
	}
	inline void blend(int x, int y, uint16_t fg, uint8_t a) const
	{
		if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h || a == 0)
			return;
		uint16_t& d = p[y * w + x];
		if (a == 255)
		{
			d = fg;
			return;
		}
		const int ia = 255 - a;
		const int dr = ((d >> 11) & 0x1F);
		const int dg = ((d >> 5) & 0x3F);
		const int db = (d & 0x1F);
		const int fr = ((fg >> 11) & 0x1F);
		const int fg_ = ((fg >> 5) & 0x3F);
		const int fb = (fg & 0x1F);
		d = (uint16_t)((((fr * a + dr * ia) / 255) << 11) |
		               (((fg_ * a + dg * ia) / 255) << 5) |
		               ((fb * a + db * ia) / 255));
	}
};

static void vgrad(const Cv& c, int x, int y, int cw, int ch, const uint8_t top[3],
                  const uint8_t bot[3])
{
	if (ch <= 0)
		return;
	for (int i = 0; i < ch; i++)
	{
		const int t = (ch == 1) ? 0 : (i * 255 / (ch - 1));
		const uint8_t r = (uint8_t)((top[0] * (255 - t) + bot[0] * t) / 255);
		const uint8_t g = (uint8_t)((top[1] * (255 - t) + bot[1] * t) / 255);
		const uint8_t b = (uint8_t)((top[2] * (255 - t) + bot[2] * t) / 255);
		c.fill(x, y + i, cw, 1, rgb565(r, g, b));
	}
}

/* Stopped vertical gradient, used for the Luna caption (the classic multi-stop
 * ramp from XP.css: 0 % #0997ff, 8 % #0053ee, 40 % #0050ee, 88/93 % #0066ff,
 * 95 % #005bff, 96-100 % #003dd7). */
struct Stop { uint8_t pos; uint8_t rgb[3]; };
static const Stop CAPTION_RAMP[] = {
	{ 0, { 9, 151, 255 } }, { 8, { 0, 83, 238 } }, { 40, { 0, 80, 238 } },
	{ 88, { 0, 102, 255 } }, { 93, { 0, 102, 255 } }, { 95, { 0, 91, 255 } },
	{ 96, { 0, 61, 215 } }, { 100, { 0, 61, 215 } },
};

static void caption_ramp(const Cv& c, int x, int y, int cw, int ch)
{
	const int nst = (int)(sizeof(CAPTION_RAMP) / sizeof(CAPTION_RAMP[0]));
	for (int i = 0; i < ch; i++)
	{
		const int p = (ch == 1) ? 0 : (i * 100 / (ch - 1));
		int k = 0;
		while (k < nst - 2 && CAPTION_RAMP[k + 1].pos <= p)
			k++;
		const Stop& a = CAPTION_RAMP[k];
		const Stop& b = CAPTION_RAMP[k + 1];
		const int span = b.pos - a.pos;
		const int t = span > 0 ? ((p - a.pos) * 255 / span) : 0;
		const uint8_t r = (uint8_t)((a.rgb[0] * (255 - t) + b.rgb[0] * t) / 255);
		const uint8_t g = (uint8_t)((a.rgb[1] * (255 - t) + b.rgb[1] * t) / 255);
		const uint8_t bl = (uint8_t)((a.rgb[2] * (255 - t) + b.rgb[2] * t) / 255);
		c.fill(x, y + i, cw, 1, rgb565(r, g, bl));
	}
}

/* ------------------------------------------------------------------- text -- */
static int text_w(const xp_font_t* f, const char* s)
{
	int w = 0;
	for (const char* p = s; *p; p++)
	{
		const int code = (unsigned char)*p;
		w += (code < 32 || code > 126) ? 6 : f->glyphs[code - 32].adv;
	}
	return w;
}

static void text_draw(const Cv& c, int x, int ytop, const xp_font_t* f, const char* s,
                      uint16_t col, int underline = -1, int shadow_dx = 0,
                      uint16_t shadow_col = 0)
{
	int pen = x;
	for (int i = 0; s[i]; i++)
	{
		const int code = (unsigned char)s[i];
		if (code < 32 || code > 126)
		{
			pen += 6;
			continue;
		}
		const xp_glyph_t& g = f->glyphs[code - 32];
		const uint8_t* bmp = f->data + g.off;
		for (int yy = 0; yy < g.h; yy++)
		{
			for (int xx = 0; xx < g.w; xx++)
			{
				const uint8_t a = bmp[yy * g.w + xx];
				if (!a)
					continue;
				if (shadow_dx)
					c.blend(pen + g.ox + xx + shadow_dx, ytop + g.oy + yy + shadow_dx,
					        shadow_col, a);
				c.blend(pen + g.ox + xx, ytop + g.oy + yy, col, a);
			}
		}
		if (i == underline)
			c.fill(pen, ytop + f->ascent + 2, g.adv, 1, col);
		pen += g.adv;
	}
}

/* ------------------------------------------------------------ menu tables -- */
enum Action
{
	AC_NONE = 0,
	AC_NEW_GAME,
	AC_HIGH_SCORE,
	AC_PAUSE,
	AC_EXIT,
	AC_SOUNDS,
	AC_MUSIC,
	AC_CONTROLS,
	AC_HELP,
	AC_ABOUT,
	AC_PLAYERS,
};

enum Check
{
	CK_NONE = 0,
	CK_SOUNDS,
	CK_MUSIC,
	CK_PLAYERS,
};

enum Kind
{
	K_ITEM = 0,
	K_SEP,
	K_SUB,
};

struct Item
{
	Msg label;
	const char* accel;
	uint8_t kind;
	uint8_t action;
	uint8_t check;
	uint8_t arg;
	const Item* sub;
	uint8_t nsub;
};

#define ITEM(l, a, act)            { l, a, K_ITEM, act, CK_NONE, 0, nullptr, 0 }
#define ITEMC(l, a, act, ck, at)   { l, a, K_ITEM, act, ck, at, nullptr, 0 }
#define SEP                        { Msg::Menu1_Game, "", K_SEP, AC_NONE, CK_NONE, 0, nullptr, 0 }
#define SUB(l, it, n)              { l, "", K_SUB, AC_NONE, CK_NONE, 0, it, n }

static const Item SUB_PLAYERS[] = {
	{ Msg::Menu1_1Player, "", K_ITEM, AC_PLAYERS, CK_PLAYERS, 1, nullptr, 0 },
	{ Msg::Menu1_2Players, "", K_ITEM, AC_PLAYERS, CK_PLAYERS, 2, nullptr, 0 },
	{ Msg::Menu1_3Players, "", K_ITEM, AC_PLAYERS, CK_PLAYERS, 3, nullptr, 0 },
	{ Msg::Menu1_4Players, "", K_ITEM, AC_PLAYERS, CK_PLAYERS, 4, nullptr, 0 },
};
#define N_SUB_PLAYERS ((int)(sizeof(SUB_PLAYERS) / sizeof(SUB_PLAYERS[0])))

static const Item MENU_GAME[] = {
	ITEM(Msg::Menu1_New_Game, "F2", AC_NEW_GAME),
	ITEM(Msg::Menu1_High_Scores, "", AC_HIGH_SCORE),
	SEP,
	ITEM(Msg::Menu1_Pause_Resume_Game, "F3", AC_PAUSE),
	SEP,
	ITEM(Msg::Menu1_Exit, "Esc", AC_EXIT),
};

static const Item MENU_OPTIONS[] = {
	ITEMC(Msg::Menu1_Sounds, "F5", AC_SOUNDS, CK_SOUNDS, 0),
	ITEMC(Msg::Menu1_Music, "F6", AC_MUSIC, CK_MUSIC, 0),
	SEP,
	ITEM(Msg::Menu1_Player_Controls, "F8", AC_CONTROLS),
	SEP,
	SUB(Msg::Menu1_Select_Players, SUB_PLAYERS, N_SUB_PLAYERS),
};

static const Item MENU_HELP[] = {
	ITEM(Msg::Menu1_Help_Topics, "F1", AC_HELP),
	SEP,
	ITEM(Msg::Menu1_About_Pinball, "", AC_ABOUT),
};

struct MenuDef
{
	Msg title;
	const Item* items;
	int count;
};

static const MenuDef MENUS[] = {
	{ Msg::Menu1_Game, MENU_GAME, (int)(sizeof(MENU_GAME) / sizeof(MENU_GAME[0])) },
	{ Msg::Menu1_Options, MENU_OPTIONS, (int)(sizeof(MENU_OPTIONS) / sizeof(MENU_OPTIONS[0])) },
	{ Msg::Menu1_Help, MENU_HELP, (int)(sizeof(MENU_HELP) / sizeof(MENU_HELP[0])) },
};
#define N_MENUS ((int)(sizeof(MENUS) / sizeof(MENUS[0])))

/* -------------------------------------------------------------- ui state -- */
static volatile int s_open_menu = -1;
static volatile int s_hot_main = -1;
static volatile int s_open_sub = -1;
static volatile int s_hot_sub = -1;
static volatile int s_pending_action = AC_NONE;
static volatile int s_pending_arg;
static volatile int s_dirty = 1;
static volatile int s_mb_dirty = 1;

/* Modes: normal shell, or a modal message box. */
static bool s_box_open;
static Msg s_box_title;
static const char* s_box_lines[6];
static int s_box_line_count;

static int s_mb_x[N_MENUS], s_mb_w[N_MENUS];

/* overlay buffers (rebuilt only when the UI state changes) */
static uint16_t* s_mb_px;    /* menu bar strip */
static uint16_t* s_pop_px;   /* main popup */
static uint16_t* s_sub_px;   /* sub menu */
static uint16_t* s_box_px;   /* message box */
static int s_pop_w, s_pop_h, s_pop_x, s_pop_y;
static int s_sub_w, s_sub_h, s_sub_x, s_sub_y;
static int s_box_w, s_box_h, s_box_x, s_box_y;
static bool s_pop_valid, s_sub_valid;

#define MB_W (WIN_R - WIN_L - 2 * BORDER)
#define POP_MAX_W 480
#define POP_MAX_H 420
#define BOX_W 520
#define BOX_H 250

static uint16_t* psram(uint32_t bytes)
{
	return (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* --------------------------------------------------------------- chrome --- */
static void draw_caption_button(const Cv& c, int x, int y, int kind)
{
	/* kind: 0 minimize, 1 maximize, 2 close */
	uint16_t edge, top, bot;
	if (kind == 2)
	{
		edge = rgb565(179, 196, 239);
		top = rgb565(240, 169, 151);
		bot = rgb565(196, 60, 27);
	}
	else
	{
		edge = rgb565(102, 150, 235);
		top = rgb565(155, 187, 250);
		bot = rgb565(48, 106, 244);
	}

	c.fill(x, y, BTN, BTN, edge);
	vgrad(c, x + 1, y + 1, BTN - 2, BTN - 2, kind == 2 ? C_BTN_CLOSE_TOP : C_BTN_TOP,
	      kind == 2 ? C_BTN_CLOSE_BOT : C_BTN_BOT);
	c.fill(x + 1, y + 1, BTN - 2, 1, top);
	c.fill(x + 1, y + BTN - 2, BTN - 2, 1, bot);

	/* glyph */
	const uint16_t white = rgb565(253, 253, 255);
	const int gx = x + BTN / 2, gy = y + BTN / 2;
	switch (kind)
	{
	case 0:
		c.fill(gx - 4, gy + 2, 8, 2, white);
		c.fill(gx - 4, gy + 4, 8, 1, rgb565(120, 140, 200));
		break;
	case 1:
		c.fill(gx - 4, gy - 4, 9, 1, white);
		c.fill(gx - 4, gy - 4, 1, 9, white);
		c.fill(gx + 4, gy - 4, 1, 9, white);
		c.fill(gx - 4, gy + 4, 9, 1, white);
		c.fill(gx - 4, gy - 2, 9, 2, white);
		break;
	default:
		for (int i = -4; i <= 4; i++)
		{
			c.put(gx + i, gy + i, white);
			c.put(gx + i + 1, gy + i, white);
			c.put(gx + i, gy - i, white);
			c.put(gx + i + 1, gy - i, white);
		}
		break;
	}
}

static void paint_chrome(uint16_t* fb, int w, int h, void* ctx)
{
	(void)ctx;
	Cv c{ fb, w, h };

	/* ---- desktop (Bliss-ish gradient with a rolling horizon) ---- */
	const int horizon = 330;
	vgrad(c, 0, 0, w, horizon, C_DESK_SKY_TOP, C_DESK_SKY_BOT);
	for (int x = 0; x < w; x++)
	{
		const int hy = horizon + (int)(22.0f * sinf((float)x / 140.0f));
		c.fill(x, hy, 1, h - hy, rgb565(60, 120, 30));
	}
	vgrad(c, 0, horizon, w, h - horizon, C_DESK_GRASS_TOP, C_DESK_GRASS_BOT);
	for (int x = 0; x < w; x++)
	{
		const int hy = horizon + (int)(22.0f * sinf((float)x / 140.0f));
		const uint8_t r = 150, g = 200, b = 90;
		for (int i = 0; i < 26; i++)
			c.blend(x, hy + i, rgb565(r, g, b), (uint8_t)(70 - i * 2));
	}

	/* ---- window shadow ---- */
	c.fill(WIN_L + 4, WIN_B, WIN_R - WIN_L, 3, rgb565(24, 40, 20));
	c.fill(WIN_R, WIN_T + 4, 3, WIN_B - WIN_T, rgb565(24, 40, 20));

	/* ---- frame: three Luna blue rings ---- */
	const uint16_t r_tl[3] = { rgb565(8, 49, 217), rgb565(22, 106, 238), rgb565(8, 85, 221) };
	const uint16_t r_br[3] = { rgb565(0, 19, 140), rgb565(0, 30, 160), rgb565(0, 59, 218) };
	c.fill(WIN_L, WIN_T, WIN_R - WIN_L, WIN_B - WIN_T, r_tl[0]);
	for (int i = 0; i < BORDER; i++)
	{
		const int ring = i < 3 ? i : 2;
		/* top / left */
		c.fill(WIN_L + i, WIN_T + i, WIN_R - WIN_L - 2 * i, 1, r_tl[ring]);
		c.fill(WIN_L + i, WIN_T + i, 1, WIN_B - WIN_T - 2 * i, r_tl[ring]);
		/* bottom / right */
		c.fill(WIN_L + i, WIN_B - 1 - i, WIN_R - WIN_L - 2 * i, 1, r_br[ring]);
		c.fill(WIN_R - 1 - i, WIN_T + i, 1, WIN_B - WIN_T - 2 * i, r_br[ring]);
	}

	/* ---- face (menu bar strip) ---- */
	c.fill(WIN_L + BORDER, CAP_B, WIN_R - WIN_L - 2 * BORDER, MEN_H, c565(C_FACE));

	/* ---- caption ---- */
	caption_ramp(c, WIN_L + BORDER, CAP_T, WIN_R - WIN_L - 2 * BORDER, CAP_H);
	/* rounded top corners: knock out the corners with the desktop colour */
	for (int i = 0; i < 10; i++)
	{
		const int cut = (int)(10.0f - sqrtf((float)(100 - (10 - i) * (10 - i))));
		for (int k = 0; k < cut; k++)
		{
			const uint16_t sky = rgb565(40, 110, 175);
			c.put(WIN_L + BORDER + k, CAP_T + i, sky);
			c.put(WIN_R - BORDER - 1 - k, CAP_T + i, sky);
		}
	}

	/* caption text */
	{
		const char* title = "3D Pinball";
		const int tx = WIN_L + BORDER + 9;
		const int ty = CAP_T + (CAP_H - xp_font_title.line_h) / 2 + 1;
		text_draw(c, tx, ty, &xp_font_title, title, c565(C_WHITE), -1, 1,
		          rgb565(15, 16, 137));
	}

	/* caption buttons */
	{
		const int by = CAP_T + (CAP_H - BTN) / 2;
		const int close_x = WIN_R - BORDER - BTN - 2;
		const int max_x = close_x - BTN_GAP - BTN;
		const int min_x = max_x - BTN_GAP - BTN;
		draw_caption_button(c, min_x, by, 0);
		draw_caption_button(c, max_x, by, 1);
		draw_caption_button(c, close_x, by, 2);
	}

	/* ---- viewport background (PPA overwrites this every frame) ---- */
	c.fill(SC_WIN_X, SC_WIN_Y, SC_WIN_W, SC_WIN_H, rgb565(0, 0, 0));
}

/* ------------------------------------------------------------- menu bar --- */
static void layout_menubar(void)
{
	int x = WIN_L + BORDER + 2;
	for (int i = 0; i < N_MENUS; i++)
	{
		const char* t = translations::GetTranslation(MENUS[i].title);
		s_mb_w[i] = text_w(&xp_font_ui, t) + 22;
		s_mb_x[i] = x;
		x += s_mb_w[i];
	}
}

static void build_menubar(void)
{
	Cv c{ s_mb_px, MB_W, MEN_H };
	c.fill(0, 0, MB_W, MEN_H, c565(C_FACE));

	for (int i = 0; i < N_MENUS; i++)
	{
		const int x = s_mb_x[i] - (WIN_L + BORDER);
		const bool hot = (s_open_menu == i);
		if (hot)
			c.fill(x, 0, s_mb_w[i], MEN_H, c565(C_HILITE));
		const char* t = translations::GetTranslation(MENUS[i].title);
		const int ty = (MEN_H - xp_font_ui.line_h) / 2 + 1;
		text_draw(c, x + 11, ty, &xp_font_ui, t, hot ? c565(C_WHITE) : c565(C_TEXT), 0);
	}
}

/* ---------------------------------------------------------------- popups --- */
static bool item_checked(const Item& it)
{
	switch (it.check)
	{
	case CK_SOUNDS: return options::Options.Sounds.V;
	case CK_MUSIC: return options::Options.Music.V;
	case CK_PLAYERS: return options::Options.Players.V == it.arg;
	default: return false;
	}
}

struct PopLayout
{
	int w, h;
	int text_x;
	int gutter;
	int accel_x; /* 0 = no accelerator column */
	int has_sub;
	int row_y[24];
};

static void popup_layout(const Item* items, int n, PopLayout& L)
{
	int label_w = 0, accel_w = 0;
	L.gutter = 0;
	L.has_sub = 0;
	for (int i = 0; i < n; i++)
	{
		if (items[i].kind == K_SEP)
			continue;
		const int lw = text_w(&xp_font_ui, translations::GetTranslation(items[i].label));
		if (lw > label_w)
			label_w = lw;
		if (items[i].accel && items[i].accel[0])
		{
			const int aw = text_w(&xp_font_ui, items[i].accel);
			if (aw > accel_w)
				accel_w = aw;
		}
		if (items[i].kind == K_SUB || (items[i].check != CK_NONE))
			L.gutter = 26;
		if (items[i].kind == K_SUB)
			L.has_sub = 1;
	}

	L.text_x = L.gutter ? L.gutter + 8 : 12;
	L.accel_x = 0;
	L.w = L.text_x + label_w + 14;
	if (accel_w)
		L.w += accel_w + 26;
	if (L.has_sub)
		L.w += 18;

	L.h = 2;
	int row = 0;
	for (int i = 0; i < n && row < 24; i++)
	{
		L.row_y[i] = L.h;
		const int hh = (items[i].kind == K_SEP) ? 9 : 25;
		L.h += hh;
		row++;
	}
	L.h += 2;
}

static void draw_check(const Cv& c, int x, int y, uint16_t col)
{
	/* 8x7 tick */
	c.fill(x + 1, y + 3, 2, 1, col);
	c.fill(x + 3, y + 4, 2, 1, col);
	c.fill(x + 5, y + 5, 1, 1, col);
	c.fill(x + 2, y + 4, 1, 1, col);
	c.fill(x + 4, y + 5, 1, 1, col);
	c.fill(x + 6, y + 2, 1, 3, col);
	c.fill(x + 7, y + 1, 1, 2, col);
	c.fill(x + 8, y, 1, 2, col);
}

static void draw_arrow(const Cv& c, int x, int y, uint16_t col)
{
	for (int i = 0; i < 5; i++)
		c.fill(x + i, y + i, 1, 9 - 2 * i, col);
}

static void build_popup(const Item* items, int n, int hot, bool sub, const PopLayout& L,
                        uint16_t* px)
{
	Cv c{ px, L.w, L.h };
	c.fill(0, 0, L.w, L.h, c565(C_POPUP_BG));

	if (L.gutter)
	{
		c.fill(1, 1, L.gutter, L.h - 2, c565(C_GUTTER));
		c.fill(L.gutter, 1, 1, L.h - 2, c565(C_SEP));
	}

	int y = 2;
	for (int i = 0; i < n; i++)
	{
		const Item& it = items[i];
		const int hh = (it.kind == K_SEP) ? 9 : 25;
		if (it.kind == K_SEP)
		{
			const int sx = L.gutter ? L.gutter + 3 : 4;
			c.fill(sx, y + 4, L.w - sx - 4, 1, c565(C_SEP));
			y += hh;
			continue;
		}
		const bool hi = (hot == i);
		if (hi)
			c.fill(1, y, L.w - 2, hh, c565(C_HILITE));

		const uint16_t col = hi ? c565(C_WHITE) : c565(C_TEXT);
		const char* label = translations::GetTranslation(it.label);
		const int ty = y + (hh - xp_font_ui.line_h) / 2 + 1;
		if (L.gutter && item_checked(it))
			draw_check(c, L.gutter - 17, ty + 4, col);
		text_draw(c, L.text_x, ty, &xp_font_ui, label, col, 0);
		if (it.accel && it.accel[0])
		{
			const int aw = text_w(&xp_font_ui, it.accel);
			text_draw(c, L.w - aw - 12, ty, &xp_font_ui, it.accel, col);
		}
		if (it.kind == K_SUB)
			draw_arrow(c, L.w - 14, y + (hh - 9) / 2, col);
		y += hh;
	}
	(void)sub;

	/* 1 px border */
	c.fill(0, 0, L.w, 1, c565(C_POPUP_EDGE));
	c.fill(0, L.h - 1, L.w, 1, c565(C_POPUP_EDGE));
	c.fill(0, 0, 1, L.h, c565(C_POPUP_EDGE));
	c.fill(L.w - 1, 0, 1, L.h, c565(C_POPUP_EDGE));
}

/* Rows are offset by 2 px (top padding); expose a helper for hit testing. */
static int popup_hit(const PopLayout& L, const Item* items, int n, int lx, int ly)
{
	if (lx < 0 || ly < 0 || lx >= L.w || ly >= L.h)
		return -1;
	int y = 2;
	for (int i = 0; i < n; i++)
	{
		const int hh = (items[i].kind == K_SEP) ? 9 : 25;
		if (ly >= y && ly < y + hh)
			return (items[i].kind == K_SEP) ? -1 : i;
		y += hh;
	}
	return -1;
}

/* -------------------------------------------------------------- geometry -- */
static PopLayout s_L0, s_L1;

static void compute_overlays(void)
{
	layout_menubar();

	if (s_open_menu < 0)
	{
		s_pop_valid = s_sub_valid = false;
		return;
	}

	const MenuDef& m = MENUS[s_open_menu];
	popup_layout(m.items, m.count, s_L0);
	s_pop_w = s_L0.w;
	s_pop_h = s_L0.h;
	s_pop_x = s_mb_x[s_open_menu] - 2;
	s_pop_y = MEN_B;
	if (s_pop_x + s_pop_w > SC_PANEL_W - 4)
		s_pop_x = SC_PANEL_W - 4 - s_pop_w;

	if (s_open_sub >= 0 && m.items[s_open_sub].sub)
	{
		const Item* si = m.items[s_open_sub].sub;
		const int sn = m.items[s_open_sub].nsub;
		popup_layout(si, sn, s_L1);
		s_sub_w = s_L1.w;
		s_sub_h = s_L1.h;
		s_sub_x = s_pop_x + s_pop_w - 3;
		s_sub_y = s_pop_y + s_L0.row_y[s_open_sub];
		if (s_sub_x + s_sub_w > SC_PANEL_W - 4)
			s_sub_x = s_pop_x - s_sub_w + 3;
		s_sub_valid = true;
	}
	else
	{
		s_sub_valid = false;
	}
	s_pop_valid = true;
}

static void rebuild_overlays(void)
{
	/* menu bar strip is always rebuilt (cheap, 750x25) */
	compute_overlays();
	build_menubar();

	if (s_pop_valid)
		build_popup(MENUS[s_open_menu].items, MENUS[s_open_menu].count, s_hot_main, false,
		            s_L0, s_pop_px);
	if (s_sub_valid)
		build_popup(MENUS[s_open_menu].items[s_open_sub].sub,
		            MENUS[s_open_menu].items[s_open_sub].nsub, s_hot_sub, true, s_L1, s_sub_px);
}

/* ------------------------------------------------------------ blit helper -- */
static void blit(uint16_t* dst, int dw, int dh, const uint16_t* src, int sw, int sh, int dx,
                 int dy)
{
	for (int y = 0; y < sh; y++)
	{
		const int ty = dy + y;
		if (ty < 0 || ty >= dh)
			continue;
		int x0 = 0, x1 = sw;
		if (dx < 0)
			x0 = -dx;
		if (dx + sw > dw)
			x1 = dw - dx;
		if (x1 <= x0)
			continue;
		memcpy(dst + ty * dw + dx + x0, src + y * sw + x0, (size_t)(x1 - x0) * 2);
	}
}

static void overlay_cb(uint16_t* fb, int w, int h, void* ctx)
{
	(void)ctx;
	/* The menu bar only changes when the UI state changes and the PPA never
	 * touches it, so it is published with sc_port_blit_all() instead of being
	 * copied into every frame. */
	if (s_box_open)
		blit(fb, w, h, s_box_px, s_box_w, s_box_h, s_box_x, s_box_y);
	if (s_pop_valid)
		blit(fb, w, h, s_pop_px, s_pop_w, s_pop_h, s_pop_x, s_pop_y);
	if (s_sub_valid)
		blit(fb, w, h, s_sub_px, s_sub_w, s_sub_h, s_sub_x, s_sub_y);
}

/* ----------------------------------------------------------- message box -- */
static void build_box(void)
{
	Cv c{ s_box_px, BOX_W, BOX_H };
	const uint16_t face = c565(C_FACE);

	c.fill(0, 0, BOX_W, BOX_H, face);

	/* frame rings */
	c.fill(0, 0, BOX_W, 1, rgb565(8, 49, 217));
	c.fill(0, 0, 1, BOX_H, rgb565(8, 49, 217));
	c.fill(0, BOX_H - 1, BOX_W, 1, rgb565(0, 19, 140));
	c.fill(BOX_W - 1, 0, 1, BOX_H, rgb565(0, 19, 140));

	/* caption */
	caption_ramp(c, 1, 1, BOX_W - 2, 30);
	text_draw(c, 10, 1 + (30 - xp_font_title.line_h) / 2 + 1, &xp_font_title,
	          translations::GetTranslation(s_box_title), c565(C_WHITE), -1, 1,
	          rgb565(15, 16, 137));
	draw_caption_button(c, BOX_W - BTN - 5, 3, 2);

	/* body */
	int y = 46;
	for (int i = 0; i < s_box_line_count; i++)
	{
		text_draw(c, 18, y, &xp_font_ui_sm, s_box_lines[i], c565(C_TEXT));
		y += xp_font_ui_sm.line_h + 5;
	}

	/* OK button (Luna) */
	const int bw = 110, bh = 30;
	const int bx = (BOX_W - bw) / 2, by = BOX_H - bh - 16;
	c.fill(bx, by, bw, bh, rgb565(0, 60, 116));
	c.fill(bx + 1, by + 1, bw - 2, bh - 2, c565(C_WHITE));
	for (int i = 0; i < bh - 4; i++)
	{
		const int t = i * 255 / (bh - 4);
		const uint8_t r = (uint8_t)(255 - (255 - 216) * t / 255);
		const uint8_t g = (uint8_t)(255 - (255 - 208) * t / 255);
		const uint8_t b = (uint8_t)(255 - (255 - 196) * t / 255);
		c.fill(bx + 2, by + 2 + i, bw - 4, 1, rgb565(r, g, b));
	}
	const char* ok = "OK";
	const int tw = text_w(&xp_font_ui, ok);
	text_draw(c, bx + (bw - tw) / 2, by + (bh - xp_font_ui.line_h) / 2, &xp_font_ui, ok,
	          c565(C_TEXT), -1, 1, rgb565(255, 255, 255));
}

static void open_box(Msg title, const char* const* lines, int n)
{
	s_box_title = title;
	s_box_line_count = n > 6 ? 6 : n;
	for (int i = 0; i < s_box_line_count; i++)
		s_box_lines[i] = lines[i];
	s_box_open = true;
	s_box_w = BOX_W;
	s_box_h = BOX_H;
	s_box_x = (SC_PANEL_W - BOX_W) / 2;
	s_box_y = (SC_PANEL_H - BOX_H) / 2;
	build_box();
}

/* ---------------------------------------------------------------- actions -- */
static void run_action(int action, int arg)
{
	switch (action)
	{
	case AC_NEW_GAME:
		winmain::new_game();
		break;
	case AC_HIGH_SCORE:
		high_score::show_high_score_dialog();
		break;
	case AC_PAUSE:
		winmain::pause();
		break;
	case AC_EXIT:
		ESP_LOGW(TAG, "exit requested from the menu");
		esp_restart();
		break;
	case AC_SOUNDS:
		options::toggle(Menu1::Sounds);
		break;
	case AC_MUSIC:
		options::toggle(Menu1::Music);
		break;
	case AC_CONTROLS:
	{
		static const char* lines[] = {
			"Left flipper   -   Z key, or touch the left half of the table",
			"Right flipper  -   / key, or touch the right half",
			"Plunger        -   Space, or touch the bottom of the table",
			"Table bump     -   X / . / Up arrow",
			"",
			"Sounds and Music can be toggled in the Options menu.",
		};
		open_box(Msg::Menu1_Player_Controls, lines, 6);
		break;
	}
	case AC_HELP:
	{
		static const char* lines[] = {
			"3D Pinball - Space Cadet",
			"",
			"Tap the panel: left half = left flipper, right half = right",
			"flipper, bottom area = plunger. The Game and Options menus",
			"are always available in the title bar.",
			"Start a new game with Game - New Game.",
		};
		open_box(Msg::Menu1_Help_Topics, lines, 6);
		break;
	}
	case AC_ABOUT:
	{
		static const char* lines[] = {
			"3D Pinball for Windows - Space Cadet",
			"",
			winmain::Version,
			"",
			"ESP32-P4 port: 1024x600 MIPI-DSI, PPA scaled viewport,",
			"ES8311 audio, MIDI music synthesised on the fly.",
		};
		open_box(Msg::Menu1_About_Pinball, lines, 6);
		break;
	}
	case AC_PLAYERS:
		options::toggle((Menu1)((int)Menu1::OnePlayer + arg - 1));
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ touch -- */
static bool in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
	return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static int menubar_hit(int x, int y)
{
	if (y < MEN_T || y >= MEN_B)
		return -1;
	for (int i = 0; i < N_MENUS; i++)
		if (x >= s_mb_x[i] && x < s_mb_x[i] + s_mb_w[i])
			return i;
	return -1;
}

/* Returns 0 = main popup, 1 = submenu */
static int overlay_hit(int x, int y, int* index)
{
	/* The touch task may run before the engine serviced the last state change;
	 * geometry is cheap to compute and must never be stale for hit testing. */
	if (s_open_menu >= 0 && !s_pop_valid)
		compute_overlays();

	if (s_sub_valid && in_rect(x, y, s_sub_x, s_sub_y, s_sub_w, s_sub_h))
	{
		const Item* si = MENUS[s_open_menu].items[s_open_sub].sub;
		*index = popup_hit(s_L1, si, MENUS[s_open_menu].items[s_open_sub].nsub,
		                   x - s_sub_x, y - s_sub_y);
		return 1;
	}
	if (s_pop_valid && in_rect(x, y, s_pop_x, s_pop_y, s_pop_w, s_pop_h))
	{
		*index = popup_hit(s_L0, MENUS[s_open_menu].items, MENUS[s_open_menu].count,
		                   x - s_pop_x, y - s_pop_y);
		return 0;
	}
	return -1;
}

static void close_all(void)
{
	s_open_menu = -1;
	s_open_sub = -1;
	s_hot_main = -1;
	s_hot_sub = -1;
	s_mb_dirty = 1;
	s_dirty = 1;
}

static int s_press_level = -1;
static int s_press_index = -1;
static bool s_press_closes = false;

bool sc_xpui_touch(int x, int y, bool down, bool move)
{
	if (s_box_open)
	{
		if (!down)
		{
			s_box_open = false;
			s_dirty = 1;
		}
		return true;
	}

	/* Drag: only move the highlight.  `down` is re-sent every touch poll, so the
	 * press must be latched here or the menu would toggle at 50 Hz. */
	if (down && move)
	{
		if (s_press_level < 0)
			return true;
		if (s_press_level == 2)
			return true; /* holding a menu bar title */
		int idx = -1;
		const int level = s_open_menu >= 0 ? overlay_hit(x, y, &idx) : -1;
		if (level == 1)
		{
			if (s_hot_sub != idx)
			{
				s_hot_sub = idx;
				s_dirty = 1;
			}
		}
		else if (level == 0)
		{
			if (s_hot_main != idx)
			{
				s_hot_main = idx;
				s_dirty = 1;
			}
		}
		return true;
	}

	if (down)
	{
		int idx = -1;
		const int level = s_open_menu >= 0 ? overlay_hit(x, y, &idx) : -1;

		if (level == 1 && idx >= 0)
		{
			s_press_level = 1;
			s_press_index = idx;
			s_hot_sub = idx;
			s_dirty = 1;
			return true;
		}
		if (level == 0 && idx >= 0)
		{
			const Item& it = MENUS[s_open_menu].items[idx];
			if (it.kind == K_SUB)
			{
				s_open_sub = (s_open_sub == idx) ? -1 : idx;
				s_hot_sub = -1;
				s_press_level = -1;
				s_press_index = -1;
				s_dirty = 1;
				return true;
			}
			s_press_level = 0;
			s_press_index = idx;
			s_hot_main = idx;
			s_dirty = 1;
			return true;
		}
		if (level == 0)
			return true; /* inside the popup but not on a row */

		const int mi = menubar_hit(x, y);
		if (mi >= 0)
		{
			/* XP opens the menu on press; a second press closes it.  Latch the
			 * press so the repeating "down" events of a held finger are inert. */
			s_press_level = 2;
			s_press_index = mi;
			if (s_open_menu == mi)
			{
				s_press_closes = true;
			}
			else
			{
				s_press_closes = false;
				s_open_menu = mi;
				s_open_sub = -1;
				s_hot_main = -1;
				s_hot_sub = -1;
				s_mb_dirty = 1;
				s_dirty = 1;
			}
			return true;
		}

		if (s_open_menu >= 0)
		{
			close_all();
			return true;
		}
		return false; /* let the game have it */
	}

	/* finger lifted */
	const int press_level = s_press_level;
	const int press_index = s_press_index;
	const bool press_closes = s_press_closes;
	int idx = -1;
	const int level = s_open_menu >= 0 ? overlay_hit(x, y, &idx) : -1;

	s_press_level = -1;
	s_press_index = -1;
	s_press_closes = false;

	if (press_level == 2)
	{
		/* open on press, close only when tapping the title of the open menu */
		if (press_closes && menubar_hit(x, y) == press_index)
			close_all();
		return true;
	}

	if (press_level >= 0 && level == press_level && idx == press_index && idx >= 0)
	{
		const Item* it = (press_level == 1)
			                 ? &MENUS[s_open_menu].items[s_open_sub].sub[idx]
			                 : &MENUS[s_open_menu].items[idx];
		s_pending_action = it->action;
		s_pending_arg = it->arg;
		close_all();
		return true;
	}

	if (press_level >= 0)
	{
		s_dirty = 1;
		return true;
	}
	return s_open_menu >= 0;
}

/* --------------------------------------------------------------- public API */
void sc_xpui_init(void)
{
	s_mb_px = psram(MB_W * MEN_H * 2);
	s_pop_px = psram(POP_MAX_W * POP_MAX_H * 2);
	s_sub_px = psram(POP_MAX_W * POP_MAX_H * 2);
	s_box_px = psram(BOX_W * BOX_H * 2);
	if (!s_mb_px || !s_pop_px || !s_sub_px || !s_box_px)
	{
		ESP_LOGE(TAG, "out of PSRAM for the window chrome");
		return;
	}

	layout_menubar();
	build_menubar();

	sc_port_set_overlay_cb(overlay_cb, nullptr);
	sc_port_paint_all(paint_chrome, nullptr);
	sc_port_blit_all(WIN_L + BORDER, MEN_T, MB_W, MEN_H, s_mb_px);
	sc_port_set_ui_touch_cb(sc_xpui_touch);

	s_mb_dirty = 0;
	s_dirty = 0;
	ESP_LOGI(TAG, "XP window chrome painted (%dx%d window)", WIN_R - WIN_L, WIN_B - WIN_T);
}

void sc_xpui_service(void)
{
	if (s_pending_action != AC_NONE)
	{
		const int a = s_pending_action;
		const int arg = s_pending_arg;
		s_pending_action = AC_NONE;
		run_action(a, arg);
		s_dirty = 1;
	}

	if (s_dirty)
	{
		s_dirty = 0;
		rebuild_overlays();
		if (s_mb_dirty)
		{
			s_mb_dirty = 0;
			sc_port_blit_all(WIN_L + BORDER, MEN_T, MB_W, MEN_H, s_mb_px);
		}
	}
}
