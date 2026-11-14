/*
 * Engine entry point and main loop for the ESP32-P4 port.
 *
 * Replaces winmain.cpp: no SDL window, no ImGui. Rendering is done by
 * render::update() into the engine's ARGB8888 vscreen and presented by
 * render::PresentVScreen() -> sc_port_present() (PPA scale + RGB565).
 */
#include "pch.h"
#include "winmain.h"

#include "options.h"
#include "pb.h"
#include "fullscrn.h"
#include "render.h"
#include "Sound.h"
#include "midi.h"
#include "high_score.h"
#include "translations.h"
#include "loader.h"

#include "sc_port.h"
#include "sc_engine.h"
#include "sc_xpui.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "sc_engine";

/* ---------------------------------------------------------------- statics */
bool winmain::single_step = false;
SDL_Window* winmain::MainWindow = nullptr;
SDL_Renderer* winmain::Renderer = nullptr;
bool winmain::LaunchBallEnabled = true;
bool winmain::HighScoresEnabled = true;
bool winmain::DemoActive = false;
int winmain::MainMenuHeight = 0;
bool winmain::restart = false;
double winmain::UpdateToFrameRatio = 2.0;
winmain::DurationMs winmain::TargetFrameTime = winmain::DurationMs(1000.0 / 120.0);

/* Game tick rate (physics) and presentation rate. */
static constexpr float SC_UPS = 120.0f;
static constexpr float SC_FPS = 60.0f;

static SemaphoreHandle_t s_lock;

static void engine_lock()
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}

static void engine_unlock()
{
	xSemaphoreGiveRecursive(s_lock);
}

/* ----------------------------------------------------------- input mapping */
static void input_press(int zone, bool down)
{
	/* Keyboard defaults: Z = left flipper, / = right flipper, Space = plunger */
	GameInput input;
	switch (zone)
	{
	case SC_ZONE_LEFT: input = {InputTypes::Keyboard, SDLK_z}; break;
	case SC_ZONE_RIGHT: input = {InputTypes::Keyboard, SDLK_SLASH}; break;
	case SC_ZONE_PLUNGER: input = {InputTypes::Keyboard, SDLK_SPACE}; break;
	default: return;
	}

	engine_lock();
	if (down)
		pb::InputDown(input);
	else
		pb::InputUp(input);
	engine_unlock();
}

static void input_cb(sc_zone_t zone, bool down)
{
	if (!s_lock)
		return;
	input_press(static_cast<int>(zone), down);
}

/* --------------------------------------------------------------- winmain API */
int winmain::WinMain(LPCSTR lpCmdLine)
{
	(void)lpCmdLine;
	return 0;
}

void winmain::memalloc_failure()
{
	ESP_LOGE(TAG, "out of memory");
	abort();
}

void winmain::end_pause()
{
	if (single_step)
	{
		pb::pause_continue();
	}
}

void winmain::new_game()
{
	end_pause();
	pb::replay_level(false);
}

void winmain::pause(bool toggle)
{
	if (toggle || !single_step)
	{
		pb::pause_continue();
	}
}

void winmain::Restart()
{
	ESP_LOGW(TAG, "restart requested");
	esp_restart();
}

void winmain::UpdateFrameRate()
{
	auto fps = options::Options.FramesPerSecond.V;
	auto ups = options::Options.UpdatesPerSecond.V;
	if (fps <= 0 || ups <= 0)
		return;
	UpdateToFrameRatio = static_cast<double>(ups) / fps;
	TargetFrameTime = DurationMs(1000.0 / ups);
}

void winmain::HandleGameBinding(GameBindings binding, bool shortcut)
{
	switch (binding)
	{
	case GameBindings::TogglePause:
		pause();
		break;
	case GameBindings::NewGame:
		new_game();
		break;
	case GameBindings::ToggleFullScreen:
		options::toggle(Menu1::Full_Screen);
		break;
	case GameBindings::ToggleSounds:
		options::toggle(Menu1::Sounds);
		break;
	case GameBindings::ToggleMusic:
		options::toggle(Menu1::Music);
		break;
	case GameBindings::ShowControlDialog:
		pause(false);
		options::ShowControlDialog();
		break;
	case GameBindings::ToggleMenuDisplay:
		options::toggle(Menu1::Show_Menu);
		break;
	case GameBindings::Exit:
		if (!shortcut)
			esp_restart();
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------- engine loop */
/* Loads all referenced WAVs in the background, lowest priority, core 1.
 * Without this the first playback of each sound would block the game thread
 * for ~0.3 s (SPIFFS read). */
static void sound_preload_task(void* arg)
{
	(void)arg;
	for (int i = 1; i < loader::get_sound_count(); i++)
	{
		loader::ensure_sound(i);
		vTaskDelay(pdMS_TO_TICKS(20));
	}
	ESP_LOGI(TAG, "sound preload finished");
	vTaskDelete(NULL);
}

static void engine_task(void* arg)
{
	(void)arg;

	s_lock = xSemaphoreCreateRecursiveMutex();

	/* Windows XP shell chrome (caption + menu bar).  Painted before the table
	 * loads so the panel is not blank during the ~5 s boot. */
	sc_xpui_init();

	ESP_LOGI(TAG, "Space Cadet engine %s", winmain::Version);

	options::InitPrimary();

	/* Game data lives in SPIFFS */
	std::vector<const char*> searchPaths{ "/spiffs/" };
	pb::SelectDatFile(searchPaths);
	if (pb::DatFileName.empty())
	{
		ESP_LOGE(TAG, "no game data found: put CADET.DAT (and SOUND/) into /spiffs");
		while (true)
			vTaskDelay(pdMS_TO_TICKS(1000));
	}
	ESP_LOGI(TAG, "using table data: %s", pb::DatFileName.c_str());

	options::InitSecondary();

	/* 600x416 table (resolution index 0) fits the PPA window 1.25x. */
	fullscrn::SetResolution(0);

	const bool mixOpened = (Mix_OpenAudio(48000, 16, 2, 1024) == 0);
	Sound::Init(mixOpened, options::Options.SoundChannels,
	            mixOpened && options::Options.Sounds,
	            options::Options.SoundVolume);
	midi::music_init(mixOpened, options::Options.MusicVolume);
	ESP_LOGI(TAG, "audio: %s, %d channels, volume %d",
	         mixOpened ? "on" : "off", (int)options::Options.SoundChannels.V,
	         (int)options::Options.SoundVolume.V);
	if (pb::init())
	{
		ESP_LOGE(TAG, "table load failed (corrupt or missing .DAT?)");
		while (true)
			vTaskDelay(pdMS_TO_TICKS(1000));
	}

	fullscrn::init();
	pb::reset_table();
	pb::firsttime_setup();
	pb::replay_level(false);

	sc_port_set_input_cb(input_cb);

	/* Background sound loading (SPIFFS is slow: ~0.3 s per WAV). */
	xTaskCreatePinnedToCore(sound_preload_task, "sc_sndpre", 6144, NULL, 2, NULL, 1);

	const double upsPeriodMs = 1000.0 / SC_UPS;
	const double fpsPeriodMs = 1000.0 / SC_FPS;
	double updateAcc = 0.0, renderAcc = 0.0;
	uint64_t lastUs = esp_timer_get_time();
	uint32_t frames = 0, frameStartMs = sc_port_millis();
	float measuredFps = 0;
	uint64_t updUsSum = 0, presUsSum = 0;
	uint32_t presCount = 0;

	ESP_LOGI(TAG, "entering main loop (%u ups / %u fps), table %dx%d",
	         (unsigned)SC_UPS, (unsigned)SC_FPS, SC_GAME_W, SC_GAME_H);

	while (true)
	{
		uint64_t nowUs = esp_timer_get_time();
		double dtMs = (nowUs - lastUs) / 1000.0;
		lastUs = nowUs;
		if (dtMs > 100.0)
			dtMs = 100.0; /* clamp after long stalls */

		updateAcc += dtMs;
		renderAcc += dtMs;

		/* Apply queued menu commands and rebuild the menu bar / popups. */
		engine_lock();
		sc_xpui_service();
		engine_unlock();

		while (updateAcc >= upsPeriodMs)
		{
			uint64_t t0 = esp_timer_get_time();
			engine_lock();
			pb::frame(static_cast<float>(upsPeriodMs));
			engine_unlock();
			updUsSum += esp_timer_get_time() - t0;
			updateAcc -= upsPeriodMs;
		}

		if (renderAcc >= fpsPeriodMs)
		{
			renderAcc = 0.0;

			uint64_t t0 = esp_timer_get_time();
			engine_lock();
			high_score::RenderHighScoreDialog();
			render::PresentVScreen();
			engine_unlock();
			presUsSum += esp_timer_get_time() - t0;
			presCount++;

			frames++;
			uint32_t nowMs = sc_port_millis();
			if (nowMs - frameStartMs >= 2000)
			{
				measuredFps = frames * 1000.0f / (nowMs - frameStartMs);
				ESP_LOGI(TAG, "fps=%.1f free_psram=%u upd=%.2fms pres=%.2fms",
				         measuredFps,
				         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
				         presCount ? (double)updUsSum / presCount / 1000.0 : 0.0,
				         presCount ? (double)presUsSum / presCount / 1000.0 : 0.0);
				frames = 0;
				frameStartMs = nowMs;
				updUsSum = presUsSum = 0;
				presCount = 0;
			}
		}

		vTaskDelay(1);
	}
}

void sc_engine_start(void)
{
	BaseType_t ok = xTaskCreatePinnedToCore(engine_task, "sc_engine", 32768, NULL, 5, NULL, 0);
	if (ok != pdPASS)
	{
		ESP_LOGE(TAG, "failed to create engine task");
	}
}
