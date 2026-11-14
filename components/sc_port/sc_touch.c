/*
 * GT911 touch -> XP shell UI (menu bar / popups) or game input zones.
 *
 *   +-----------------------------+
 *   |  left flipper | right flipper|
 *   |               |             |
 *   |        plunger (bottom)     |
 *   +-----------------------------+
 *
 * Touches that land on the window chrome (caption / menu bar / open menu) are
 * delivered to the UI hook first; everything else in the viewport is a game
 * input zone.
 */
#include "sc_port.h"
#include "sc_board.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lcd_touch.h"

static const char *TAG = "sc_touch";

#define MAX_TRACKS 10

enum { TRK_IDLE = 0, TRK_ZONE, TRK_UI };

static sc_input_cb_t s_cb;
static sc_ui_touch_cb_t s_ui_cb;
static uint8_t s_track_kind[MAX_TRACKS];
static int8_t s_track_zone[MAX_TRACKS];
static int16_t s_last_x[MAX_TRACKS];
static int16_t s_last_y[MAX_TRACKS];

void sc_port_set_input_cb(sc_input_cb_t cb)
{
    s_cb = cb;
}

void sc_port_set_ui_touch_cb(sc_ui_touch_cb_t cb)
{
    s_ui_cb = cb;
}

static int zone_from_point(uint16_t x, uint16_t y)
{
    if (x < SC_WIN_X || x >= SC_WIN_X + SC_WIN_W ||
        y < SC_WIN_Y || y >= SC_WIN_Y + SC_WIN_H) {
        return -1;
    }

    if (y >= SC_WIN_Y + (SC_WIN_H * 4) / 5) {
        return SC_ZONE_PLUNGER; /* bottom 20% = "space" */
    }
    return (x < SC_WIN_X + SC_WIN_W / 2) ? SC_ZONE_LEFT : SC_ZONE_RIGHT;
}

static void touch_task(void *arg)
{
    esp_lcd_touch_handle_t tp = sc_board_touch();
    esp_lcd_touch_point_data_t pts[CONFIG_ESP_LCD_TOUCH_MAX_POINTS];
    uint8_t count = 0;

    memset(s_track_kind, TRK_IDLE, sizeof(s_track_kind));

    while (true) {
        bool present[MAX_TRACKS];
        int16_t px[MAX_TRACKS], py[MAX_TRACKS];
        memset(present, 0, sizeof(present));

        esp_lcd_touch_read_data(tp);
        count = 0;
        if (esp_lcd_touch_get_data(tp, pts, &count, CONFIG_ESP_LCD_TOUCH_MAX_POINTS) == ESP_OK) {
            for (int i = 0; i < count; i++) {
                int id = pts[i].track_id;
                if (id < 0 || id >= MAX_TRACKS) {
                    continue;
                }
                present[id] = true;
                px[id] = (int16_t)pts[i].x;
                py[id] = (int16_t)pts[i].y;
            }
        }

        for (int id = 0; id < MAX_TRACKS; id++) {
            if (present[id]) {
                s_last_x[id] = px[id];
                s_last_y[id] = py[id];

                if (s_track_kind[id] == TRK_UI) {
                    if (s_ui_cb) {
                        s_ui_cb(px[id], py[id], true, true);
                    }
                } else if (s_track_kind[id] == TRK_ZONE) {
                    /* keep the original zone until the finger lifts */
                } else if (s_ui_cb && s_ui_cb(px[id], py[id], true, false)) {
                    s_track_kind[id] = TRK_UI;
                } else {
                    int zone = zone_from_point((uint16_t)px[id], (uint16_t)py[id]);
                    if (zone >= 0) {
                        s_track_kind[id] = TRK_ZONE;
                        s_track_zone[id] = (int8_t)zone;
                        if (s_cb) {
                            s_cb((sc_zone_t)zone, true);
                        }
                    }
                }
            } else if (s_track_kind[id] != TRK_IDLE) {
                if (s_track_kind[id] == TRK_UI) {
                    if (s_ui_cb) {
                        s_ui_cb(s_last_x[id], s_last_y[id], false, false);
                    }
                } else if (s_cb) {
                    s_cb((sc_zone_t)s_track_zone[id], false);
                }
                s_track_kind[id] = TRK_IDLE;
            }
        }

        /* GT911 needs >= 20 ms between reads or it reports phantom points */
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

esp_err_t sc_touch_start(void)
{
    /* 12 KB: the GT911/I2C stack plus the XP shell hit-testing chain (the UI
     * callback runs in this task). 4 KB overflows the canary. */
    if (xTaskCreate(touch_task, "sc_touch", 12288, NULL, 6, NULL) != pdPASS) {
        ESP_LOGE(TAG, "touch task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
