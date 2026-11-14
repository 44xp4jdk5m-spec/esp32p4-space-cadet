/*
 * PPA based display pipeline.
 *
 *  engine (ARGB8888, 600x416)
 *      -> PPA SRM: scale 1.25x + ARGB8888->RGB565
 *      -> DPI frame buffer at (137,40) inside 1024x600
 *      -> esp_lcd_panel_draw_bitmap() zero-copy buffer flip
 */
#include "sc_port.h"
#include "sc_board.h"

#include <string.h>
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "driver/ppa.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sc_display";

#define FB_BYTES (SC_PANEL_W * SC_PANEL_H * 2)

static ppa_client_handle_t s_srm;
static ppa_client_handle_t s_fill;
static int s_fb_idx;
static sc_overlay_cb_t s_overlay_cb;
static void *s_overlay_ctx;

int sc_port_fb_count(void)
{
    return sc_board_fb_count();
}

uint16_t *sc_port_fb_at(int index)
{
    if (index < 0 || index >= sc_board_fb_count()) {
        return NULL;
    }
    return (uint16_t *)sc_board_framebuffers()[index];
}

void sc_port_set_overlay_cb(sc_overlay_cb_t cb, void *ctx)
{
    s_overlay_cb = cb;
    s_overlay_ctx = ctx;
}

void sc_port_paint_all(sc_paint_cb_t cb, void *ctx)
{
    if (!cb) {
        return;
    }
    void **fbs = sc_board_framebuffers();
    int n = sc_board_fb_count();
    for (int i = 0; i < n; i++) {
        cb((uint16_t *)fbs[i], SC_PANEL_W, SC_PANEL_H, ctx);
    }
    /* Show the freshly painted chrome right away. */
    if (n > 0) {
        esp_lcd_panel_draw_bitmap(sc_board_panel(), 0, 0, SC_PANEL_W, SC_PANEL_H, fbs[s_fb_idx]);
    }
}

void sc_port_blit_all(int x, int y, int w, int h, const uint16_t *src)
{
    if (!src || w <= 0 || h <= 0) {
        return;
    }
    if (x < 0 || y < 0 || x + w > SC_PANEL_W || y + h > SC_PANEL_H) {
        return;
    }
    void **fbs = sc_board_framebuffers();
    int n = sc_board_fb_count();
    for (int i = 0; i < n; i++) {
        uint16_t *fb = (uint16_t *)fbs[i];
        for (int row = 0; row < h; row++) {
            memcpy(fb + (y + row) * SC_PANEL_W + x, src + row * w, (size_t)w * 2);
        }
    }
    if (n > 0) {
        esp_lcd_panel_draw_bitmap(sc_board_panel(), 0, 0, SC_PANEL_W, SC_PANEL_H, fbs[s_fb_idx]);
    }
}

esp_err_t sc_display_init(void)
{
    ppa_client_config_t cfg = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128,
    };
    ESP_RETURN_ON_ERROR(ppa_register_client(&cfg, &s_srm), TAG, "ppa srm client");

    cfg.oper_type = PPA_OPERATION_FILL;
    ESP_RETURN_ON_ERROR(ppa_register_client(&cfg, &s_fill), TAG, "ppa fill client");

    /* Paint the border area of every frame buffer once (dark slate). */
    void **fbs = sc_board_framebuffers();
    int n = sc_board_fb_count();
    for (int i = 0; i < n; i++) {
        ppa_fill_oper_config_t fill = {
            .out = {
                .buffer = fbs[i],
                .buffer_size = FB_BYTES,
                .pic_w = SC_PANEL_W,
                .pic_h = SC_PANEL_H,
                .block_offset_x = 0,
                .block_offset_y = 0,
                .fill_cm = PPA_FILL_COLOR_MODE_RGB565,
            },
            .fill_block_w = SC_PANEL_W,
            .fill_block_h = SC_PANEL_H,
            .fill_argb_color = { .val = 0xFF101318 },
            .mode = PPA_TRANS_MODE_BLOCKING,
        };
        ESP_RETURN_ON_ERROR(ppa_do_fill(s_fill, &fill), TAG, "ppa fill fb %d", i);
    }

    s_fb_idx = 0;


    /* Flip the cleared buffer immediately: the panel is lit and shows the
     * slate border while the table loads (~5 s). */
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(sc_board_panel(), 0, 0, SC_PANEL_W, SC_PANEL_H, fbs[0]));

    ESP_LOGI(TAG, "PPA pipeline ready (%d frame buffers)", n);
    return ESP_OK;
}

esp_err_t sc_port_present(const void *argb8888, int w, int h)
{
    if (!argb8888) {
        return ESP_ERR_INVALID_ARG;
    }

    void **fbs = sc_board_framebuffers();
    int n = sc_board_fb_count();
    if (n <= 0) {
        return ESP_ERR_INVALID_STATE;
    }

    void *fb = fbs[s_fb_idx];
    s_fb_idx = (s_fb_idx + 1) % n;

    ppa_srm_oper_config_t srm = {
        .in = {
            .buffer = argb8888,
            .pic_w = (uint32_t)w,
            .pic_h = (uint32_t)h,
            .block_w = (uint32_t)w,
            .block_h = (uint32_t)h,
            .block_offset_x = 0,
            .block_offset_y = 0,
            .srm_cm = PPA_SRM_COLOR_MODE_ARGB8888,
        },
        .out = {
            .buffer = fb,
            .buffer_size = FB_BYTES,
            .pic_w = SC_PANEL_W,
            .pic_h = SC_PANEL_H,
            .block_offset_x = SC_WIN_X,
            .block_offset_y = SC_WIN_Y,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = (float)SC_WIN_W / (float)w,
        .scale_y = (float)SC_WIN_H / (float)h,
        .mirror_x = false,
        .mirror_y = false,
        .rgb_swap = false,
        .byte_swap = false,
        .alpha_update_mode = PPA_ALPHA_NO_CHANGE,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };

    uint64_t t0 = esp_timer_get_time();
    esp_err_t srm_err = ppa_do_scale_rotate_mirror(s_srm, &srm);
    uint64_t t1 = esp_timer_get_time();
    if (srm_err != ESP_OK)
    {
        static int srm_err_count;
        if (srm_err_count++ < 5)
            ESP_LOGE(TAG, "ppa srm failed: %s", esp_err_to_name(srm_err));
        return srm_err;
    }

    /* Chrome that changes per frame (menu bar / popups) is composited on top
     * of the scaled game image before the buffer is handed to the panel. */
    if (s_overlay_cb) {
        s_overlay_cb((uint16_t *)fb, SC_PANEL_W, SC_PANEL_H, s_overlay_ctx);
    }

    /* color_data points into an internal DPI frame buffer -> zero-copy flip */
    esp_err_t err = esp_lcd_panel_draw_bitmap(sc_board_panel(), 0, 0, SC_PANEL_W, SC_PANEL_H, fb);
    uint64_t t2 = esp_timer_get_time();

    static int timing_logs;
    if (timing_logs < 8)
    {
        timing_logs++;
        ESP_LOGI(TAG, "ppa=%.2fms flip=%.2fms err=%s",
                 (t1 - t0) / 1000.0, (t2 - t1) / 1000.0, esp_err_to_name(err));
    }
    if (err != ESP_OK)
    {
        static int err_count;
        if (err_count++ < 5)
            ESP_LOGE(TAG, "draw_bitmap failed: %s", esp_err_to_name(err));
    }
    return err;
}

void sc_port_vsync_wait(uint32_t timeout_ms)
{
    SemaphoreHandle_t sem = sc_board_vsync_sem();
    if (sem) {
        xSemaphoreTake(sem, pdMS_TO_TICKS(timeout_ms));
    }
}
