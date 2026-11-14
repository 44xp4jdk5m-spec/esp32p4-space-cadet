# Space Cadet Pinball — ESP32-P4 port

Port of the decompiled *3D Pinball for Windows – Space Cadet* (`k4zmu2a/SpaceCadetPinball`,
C++17) to ESP-IDF 5.5 on the **Waveshare ESP32-P4-WIFI6-Touch-LCD-7B**
(1024×600 MIPI-DSI, GT911 touch, 32 MB PSRAM).

The 600×416 game frame is rendered in ARGB8888 on the CPU, then **scaled 1.25× and
converted to RGB565 by the PPA** straight into a MIPI-DSI frame buffer. The game
window (750×520) sits inside the panel with a 40 px strip at the top reserved for
the future LVGL tab bar / virtual gamepad.

```
decompiled engine (C++17)          ESP32-P4
+-----------------------+    +--------------------------------------+
| pb::frame() 120 Hz    |    | 2x RISC-V @360 MHz + FPU             |
| render::update()      |    |                                      |
|  600x416 ARGB8888     |    |                                      |
+----------+------------+    |                                      |
           | BmpBufPtr1      |                                      |
           v                 |                                      |
    PPA SRM (driver/ppa.h) --+--> scale 1.25x, ARGB8888 -> RGB565   |
           |                 |    block offset (136,40) in 1024x600  |
           v                 |                                      |
  DPI frame buffer (PSRAM) --+--> esp_lcd_panel_draw_bitmap() flip  |
                             |    zero-copy (buffer is an FB)        |
                             +--------------------------------------+
```

## Status

| Area | State |
|---|---|
| Display bring-up (EK79007 DSI, 3 FBs, backlight PWM) | done |
| PPA scale + RGB565 conversion + zero-copy FB flip | done |
| Decompiled engine (physics, table, lights, score, text) | done |
| Touch input (left/right flipper, bottom plunger) | done |
| SPIFFS `storage` partition packed from `spiffs/` | done |
| PSRAM allocator override for engine surfaces | done |
| Measured on hardware | **58.8 fps, 15.2 ms PPA present, 5.1 s boot, 25 MB free PSRAM** |
| Audio: ES8311 + I2S + 8-channel software mixer | done (WAV, PCM 8/16-bit) |
| Music (MIDI) | done — SMF parser + 24-voice wavetable synth (`sc_synth.c`) |
| Windows XP (Luna) window chrome + Game/Options/Help menus | done (`sc_xpui.cpp`) |
| LVGL tab bar + virtual gamepad | not started (the XP menu bar supersedes it) |
| On-screen high-score name entry | headless auto-place |

## Layout

```
CMakeLists.txt              ESP-IDF project
partitions.csv              app 8 MB + storage (SPIFFS) 16 MB
sdkconfig.defaults          360 MHz, 200 MHz PSRAM, RTTI, custom partitions
spiffs/                     <-- put CADET.DAT + SOUND/ here
main/                       C entry: board init, SPIFFS mount, engine start
decomp/                     pristine upstream decompilation (reference only)
components/sc_port/         board layer (C): DSI panel, GT911, PPA, SPIFFS
components/spacecadet/
    engine/                 decompiled engine sources (patched platform bits)
    port/                   SDL/Win32 replacement layer
        sdl_compat.[ch]     mini SDL2 + SDL_mixer surface
        imgui_compat.h      ImU32/ImVec2/... types only, no ImGui code
        sc_options.cpp      options + ini persistence on SPIFFS
        sc_winmain.cpp      game loop, touch->input mapping, engine entry
        sc_midi.cpp         MIDI backend (loads PINBALL.MID through sc_synth)
        sc_synth.[ch]       SMF parser + fixed point wavetable synthesiser
        sc_xpui.[ch]        Windows XP caption/menu bar, popups, message box
        xp_font.[ch]        8-bit alpha UI fonts (generated, tools/gen_xp_font.py)
        sc_mem.cpp          global new/delete -> PSRAM, 128-byte aligned
```

## Windows XP window chrome

The panel shows a Luna window around the 750x520 viewport:

```
+--------------------------------------------------+  <- blue rounded caption bar
| 3D Pinball                        _   []   [X]  |     34 px, 3-ring frame
+--------------------------------------------------+
| Game   Options   Help                            |  <- 25 px menu bar (#ECE9D8)
+--------------------------------------------------+
|                                                  |
|              750x520 PPA viewport                |
|                                                  |
+--------------------------------------------------+
```

* All XP metrics are the 96 dpi values scaled 1.25x (caption 27->34 px, menu bar
  20->25 px, caption buttons 21->26 px, frame 3->5 px) so the chrome matches the
  PPA scale factor, and the Luna caption ramp / highlight colours (#316AC5) are
  the documented XP values.
* The chrome is composed **once** into the three DPI frame buffers with normal
  C drawing code; the PPA only ever writes the viewport rectangle, so the static
  window costs 0 us per frame. Only the menu bar strip (~38 KB) and an open
  popup are blasted on top of the finished frame in `sc_port_set_overlay_cb()`,
  which keeps the 58.8 fps.
* Menus: Game (New Game, High Scores, Pause/Resume, Exit), Options (Sounds,
  Music, Player Controls, Select Players submenu), Help (Help Topics, About).
  Taps are routed through `sc_port_set_ui_touch_cb()`; popups carry XP check
  marks, separators, submenu arrows and a blue row highlight.
* The shell is drawn with plain C rather than LVGL: an LVGL 1024x600 canvas
  cannot share the zero-copy PPA flip pipeline without an extra full-screen
  blend per frame.

`tools/xp_preview/run.sh options` builds the real `sc_xpui.cpp` on the host and
writes `out/options.bmp`, so the layout can be checked without flashing.

## Build & flash

```bash
source ~/esp/esp-idf/export.sh
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM0 flash monitor     # adjust port
```

Flash image includes the SPIFFS image (`build/storage.bin` @ `0x810000`), so any
file change in `spiffs/` is flashed by `idf.py flash`.

## Game data (SPIFFS)

`spiffs/` is packed into the `storage` partition (mounted at `/spiffs`):
```
spiffs/CADET.DAT
spiffs/SOUND/*.WAV      (Full Tilt sound effects)
spiffs/sound/*.WAV      (3DPB sound effects; also flat in /spiffs works)
spiffs/*.MID            (music; rendered by the on-device synth)
```

The music has no hardware MIDI here: `sc_synth.c` parses `PINBALL.MID` into a
sample-accurate event list (tempo changes included) and renders it with 24
fixed-point voices and four wavetable timbres into the same 48 kHz block the
WAV mixer produces. Cost is ~0.3 ms per 512-frame block. `tools/midi_test/run.sh`
renders it to a WAV on the host for a quick check.

The WAV loader is a full SDL_mixer-style mixer: PCM 8/16-bit, mono/stereo,
any sample rate (linearly resampled to 48 kHz), 8 channels, per-sound volume and
`Mix_SetPosition()` panning. Sounds are **lazy-loaded** (first playback) and a
low-priority task preloads all of them in the background after the table is up,
so SPIFFS read latency (~0.3 s per file) never stalls gameplay.

A short 880 Hz chirp plays at boot to confirm codec + PA + speaker.

Note: SPIFFS object names are limited to 32 characters **including** the
folder, e.g. `/sound/SOUND131.WAV` is fine. Files moved out of `spiffs/` during
bring-up are in `game_extras/` (original exe, FONT.DAT, duplicate DAT).

The original game data is proprietary and is **not** included. Full Tilt mode
(`CADET.DAT`) uses resolution index 0 (600×416) so the frame fits the PPA window.
Plain 3DPB data (`PINBALL.DAT`) also works: the 21 KB `PB_MSGFT.bin` bitmap font
shipped with the decompilation is linked into the firmware (see
`tools/gen_font.py`) and injected as the `pbmsg_ft` group, so in-game messages
render. `DEMO.DAT` is accepted as well.

## First boot

Expected monitor output (~5 s to game):

```
I (...) sc_port: SPIFFS: 937950/14530113 bytes used at /spiffs
I (...) sc_board: MIPI-DSI panel up: 1024x600, 3 frame buffers
I (...) sc_display: PPA pipeline ready (3 frame buffers)
I (...) sc_board: GT911 at 0x5D
I (...) sc_engine: using table data: PINBALL.DAT
I (...) sc_pb: table built (1 balls)
I (...) sc_engine: entering main loop (120 ups / 60 fps), table 600x416
I (...) sc_engine: fps=58.8 free_psram=25269772 upd=0.13ms pres=15.16ms
```

If `sc_engine: no game data found` appears, `spiffs/CADET.DAT` is missing —
add it and re-run `idf.py flash`.

## Hardware config notes

Two options in `sdkconfig.defaults` are required on this board:

```
CONFIG_SPIFFS_PAGE_SIZE=1024       # max allowed; fewer index pages = faster opens
CONFIG_SPI_FLASH_SUPPORT_GD_CHIP=y # GigaDevice 32 MB part, needed above 16 MB
```

Without them SPIFFS fails with `partition is too large for spiffs_page_ix type`
and the bootloader warns that flash access beyond 16 MB is unsupported.

## Controls

Touch zones inside the scaled window:

```
+--------------------------------------+
|  LEFT FLIPPER        RIGHT FLIPPER   |
|  (left half)         (right half)    |
|                                      |
|          bottom 20% = PLUNGER        |
+--------------------------------------+
```

Input is synthesised as the engine's default keyboard bindings
(`Z` left flipper, `/` right flipper, `Space` plunger) and goes through
`options::MapGameInput()` → `pb::InputDown/Up()` under a recursive mutex.
Taps on the window chrome are consumed by the XP shell instead: the menu bar
opens `Game` / `Options` / `Help`, and a second tap on a popup row runs the
command (New Game, Pause, Sounds, Music, Select Players, Help, About, Exit).
## Tuning

`components/sc_port/include/sc_port.h`:

```c
#define SC_WIN_SCALE 1.25f   /* 600x416 -> 750x520 */
#define SC_WIN_W 750
#define SC_WIN_H 520
#define SC_WIN_X 136         /* keep even: PPA block offset */
#define SC_WIN_Y 70          /* caption (34) + menu bar (25) + frame (5) + 6 */
```

With `SC_WIN_SCALE`, update `SC_WIN_W/H` to `SC_GAME_W/H * scale` (must be even).

Frame rates are in `port/sc_winmain.cpp` (`SC_UPS = 120`, `SC_FPS = 60`).
The PPA present costs ~15.2 ms/frame, so 60 fps is the practical ceiling; the
loop holds 58.8 fps on hardware. Lower `SC_FPS` to 30 for extra headroom.

Boot takes ~5 s: 1.1 s DAT parse, 3.3 s table construction, then first paint.
Missing `.WAV` lookups on SPIFFS cost ~0.7 s each, so sound probing is skipped
while the mixer is closed (`Sound::IsOpen()` guard in `loader.cpp`).

## What was replaced ("missing API") 

* **SDL2** — mini compatibility layer: timing, hints, message box, window stubs,
  texture/renderer no-ops (the engine never needed real SDL rendering on device).
* **Dear ImGui** — all UI paths removed: text boxes use the DAT bitmap message
  font, options use a plain `pinball.ini` on SPIFFS, high scores auto-place.
* **DirectDraw-era fullscreen code** — `fullscrn` now reports the PPA window size.
* **SDL_mixer / MIDI** — WAV mixing is reimplemented in `sdl_compat.cpp`
  (8/16-bit, any rate, panning) and MIDI playback is a real SMF parser plus a
  wavetable synth (`sc_synth.c`); `Mix_*` entry points stay the same.
* **`operator new/delete`** — engine allocations go to PSRAM (128-byte aligned,
  PPA-friendly); without this a 1 MB vscreen would exhaust internal RAM.

## Next steps

1. **High-score name entry**: touch keyboard overlay, then remove the headless
   auto-place path.
2. Optional: a second synth timbre pass (per-instrument envelopes) if the MIDI
   music should sound closer to the Windows GS synth.
3. Optional: DMA2D for popup compositing (the CPU blit is already < 1 ms).

## Legal

Engine source from the SpaceCadetPinball decompilation project (see
`decomp/LICENSE`). Game assets (`CADET.DAT`, WAVs, MIDI) are Microsoft /
Cinematronics content and must be supplied by the user.
