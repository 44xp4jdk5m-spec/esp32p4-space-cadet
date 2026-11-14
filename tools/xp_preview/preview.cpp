/*
 * Host preview of the shipping XP window chrome (components/spacecadet/port/
 * sc_xpui.cpp).  Renders the real drawing code into a 1024x600 RGB565 buffer,
 * emulates one PPA present (the viewport is rewritten every frame) and writes
 * a BMP so the layout can be checked without the panel.
 *
 *   ./run.sh options     -> options menu open
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <math.h>

#include "sc_xpui.h"
#include "sc_port.h"

#include "options.h"
#include "pb.h"
#include "winmain.h"
#include "high_score.h"
#include "fullscrn.h"
#include "translations.h"

/* ---- engine stubs ---------------------------------------------------- */
optionsStruct options::Options{};
void options::toggle(Menu1) {}
void winmain::new_game() {}
void winmain::pause(bool) {}
void high_score::show_high_score_dialog() {}
int fullscrn::set_screen_mode(int f) { return f; }
void fullscrn::window_size_changed() {}
bool pb::quickFlag = false;

static const char* label(Msg id)
{
	switch (id)
	{
	case Msg::Menu1_New_Game: return "New Game";
	case Msg::Menu1_About_Pinball: return "About 3D Pinball";
	case Msg::Menu1_High_Scores: return "High Scores...";
	case Msg::Menu1_Exit: return "Exit";
	case Msg::Menu1_Sounds: return "Sounds";
	case Msg::Menu1_Music: return "Music";
	case Msg::Menu1_Help_Topics: return "Help Topics";
	case Msg::Menu1_Pause_Resume_Game: return "Pause/Resume Game";
	case Msg::Menu1_Player_Controls: return "Player Controls";
	case Msg::Menu1_1Player: return "1 Player";
	case Msg::Menu1_2Players: return "2 Players";
	case Msg::Menu1_3Players: return "3 Players";
	case Msg::Menu1_4Players: return "4 Players";
	case Msg::Menu1_Game: return "Game";
	case Msg::Menu1_Options: return "Options";
	case Msg::Menu1_Select_Players: return "Select Players";
	case Msg::Menu1_Help: return "Help";
	default: return "?";
	}
}
const char* translations::GetTranslation(Msg id) { return label(id); }

/* ---- port stubs ------------------------------------------------------ */
static uint16_t g_fb[SC_PANEL_W * SC_PANEL_H];
static uint16_t g_chrome[SC_PANEL_W * SC_PANEL_H];
static sc_overlay_cb_t g_overlay;

extern "C" void sc_port_set_overlay_cb(sc_overlay_cb_t cb, void*)
{
	g_overlay = cb;
}
extern "C" void sc_port_set_ui_touch_cb(sc_ui_touch_cb_t) {}
extern "C" void sc_port_paint_all(sc_paint_cb_t cb, void* ctx)
{
	cb(g_fb, SC_PANEL_W, SC_PANEL_H, ctx);
	memcpy(g_chrome, g_fb, sizeof(g_fb));
}
extern "C" void sc_port_blit_all(int x, int y, int w, int h, const uint16_t* src)
{
	for (int row = 0; row < h; row++)
	{
		memcpy(g_fb + (y + row) * SC_PANEL_W + x, src + row * w, (size_t)w * 2);
		memcpy(g_chrome + (y + row) * SC_PANEL_W + x, src + row * w, (size_t)w * 2);
	}
}

/* ---- mock pinball table ---------------------------------------------- */
static void mock_viewport()
{
	for (int y = 0; y < SC_WIN_H; y++)
	{
		const float t = (float)y / (SC_WIN_H - 1);
		const int r = (int)(18 + 60 * t), g = (int)(40 + 80 * t), b = (int)(30 + 40 * t);
		const uint16_t col =
			(uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
		uint16_t* row = g_fb + (SC_WIN_Y + y) * SC_PANEL_W + SC_WIN_X;
		for (int x = 0; x < SC_WIN_W; x++)
			row[x] = col;
	}
	/* a few "table" shapes so the window framing is visible */
	for (int i = 0; i < 3; i++)
	{
		const int cx = SC_WIN_X + 180 + i * 200, cy = SC_WIN_Y + 200;
		for (int y = -40; y <= 40; y++)
			for (int x = -40; x <= 40; x++)
				if (x * x + y * y < 1600)
					g_fb[(cy + y) * SC_PANEL_W + cx + x] = 0xF7E0;
	}
	for (int x = SC_WIN_X + 40; x < SC_WIN_X + SC_WIN_W - 40; x++)
		g_fb[(SC_WIN_Y + SC_WIN_H - 60) * SC_PANEL_W + x] = 0xFFFF;
}

static void present()
{
	memcpy(g_fb, g_chrome, sizeof(g_fb));
	mock_viewport();
	if (g_overlay)
		g_overlay(g_fb, SC_PANEL_W, SC_PANEL_H, nullptr);
}

static void write_bmp(const char* path)
{
	FILE* f = fopen(path, "wb");
	if (!f)
		return;
	const int W = SC_PANEL_W, H = SC_PANEL_H;
	const int pad = (4 - (W * 3) % 4) % 4;
	const int data = (W * 3 + pad) * H;
	const int size = 54 + data;
	unsigned char hdr[54] = { 'B', 'M' };
	auto put32 = [&](int off, int v)
	{
		hdr[off] = (unsigned char)(v & 0xFF);
		hdr[off + 1] = (unsigned char)((v >> 8) & 0xFF);
		hdr[off + 2] = (unsigned char)((v >> 16) & 0xFF);
		hdr[off + 3] = (unsigned char)((v >> 24) & 0xFF);
	};
	put32(2, size);
	put32(10, 54);
	put32(14, 40);
	put32(18, W);
	put32(22, H);
	hdr[26] = 1;
	hdr[28] = 24;
	put32(34, data);
	fwrite(hdr, 1, 54, f);
	unsigned char* row = (unsigned char*)malloc((size_t)W * 3 + pad);
	for (int y = H - 1; y >= 0; y--)
	{
		for (int x = 0; x < W; x++)
		{
			const uint16_t c = g_fb[y * W + x];
			const unsigned char r = (unsigned char)(((c >> 11) & 0x1F) << 3);
			const unsigned char g = (unsigned char)(((c >> 5) & 0x3F) << 2);
			const unsigned char b = (unsigned char)((c & 0x1F) << 3);
			row[x * 3 + 0] = b;
			row[x * 3 + 1] = g;
			row[x * 3 + 2] = r;
		}
		memset(row + W * 3, 0, (size_t)pad);
		fwrite(row, 1, (size_t)W * 3 + pad, f);
	}
	free(row);
	fclose(f);
}

int main(int argc, char** argv)
{
	const std::string mode = argc > 1 ? argv[1] : "chrome";
	const char* out = argc > 2 ? argv[2] : "xpui.bmp";

	sc_xpui_init();

	auto tap = [](int x, int y)
	{
		sc_xpui_touch(x, y, true, false);
		sc_xpui_touch(x, y, false, false);
		sc_xpui_service(); /* the engine calls this every loop iteration */
	};
	auto press = [](int x, int y)
	{
		sc_xpui_touch(x, y, true, false);
		sc_xpui_service();
	};

	const int y = 57; /* middle of the menu bar */
	if (mode == "game")
		tap(160, y);
	else if (mode == "options")
		tap(215, y);
	else if (mode == "hover")
	{
		tap(215, y);
		press(240, 143); /* Player Controls row */
	}
	else if (mode == "sub")
	{
		tap(215, y);
		press(240, 177); /* Select Players row */
	}
	else if (mode == "hold")
	{
		/* the touch task re-sends down+move every poll while the finger rests */
		press(215, y);
		for (int i = 0; i < 6; i++)
		{
			sc_xpui_touch(215, y, true, true);
			sc_xpui_service();
		}
	}
	else if (mode == "help")
		tap(285, y);
	else if (mode == "about")
	{
		tap(285, y);
		tap(300, 118); /* About item */
	}

	sc_xpui_service();
	present();
	write_bmp(out);
	printf("wrote %s (mode %s)\n", out, mode.c_str());
	return 0;
}
