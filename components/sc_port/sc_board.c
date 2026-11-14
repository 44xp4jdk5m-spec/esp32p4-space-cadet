#include "sc_port.h"

#include <string.h>
#include "esp_log.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_ek79007.h"
#include "esp_ldo_regulator.h"
#include "driver/gpio.h"
#include "driver/ledc.h"

#include "esp_lcd_touch.h"
#include "esp_lcd_touch_gt911.h"
#include "driver/i2c_master.h"

static const char *TAG = "sc_board";

/* Waveshare ESP32-P4-WIFI6-Touch-LCD-7B pinout */
#define SC_LCD_RST        33
#define SC_LCD_BACKLIGHT  32
#define SC_I2C_SDA        7
#define SC_I2C_SCL        8
#define SC_I2C_NUM        1

#define SC_MIPI_LDO_CHAN  3
#define SC_MIPI_LDO_MV    2500

static esp_ldo_channel_handle_t s_ldo;
static esp_lcd_dsi_bus_handle_t s_dsi_bus;
static esp_lcd_panel_io_handle_t s_dbi_io;
static esp_lcd_panel_handle_t s_panel;
static void *s_fbs[3];
static int s_fb_count;

static i2c_master_bus_handle_t s_i2c_bus;
static esp_lcd_touch_handle_t s_touch;

static SemaphoreHandle_t s_vsync_sem;

IRAM_ATTR static bool on_refresh_done(esp_lcd_panel_handle_t panel,
                                      esp_lcd_dpi_panel_event_data_t *edata,
                                      void *user_ctx)
{
    (void)panel;
    (void)edata;
    BaseType_t hp = pdFALSE;
    if (s_vsync_sem) {
        xSemaphoreGiveFromISR(s_vsync_sem, &hp);
    }
    return hp == pdTRUE;
}

static esp_err_t backlight_init(void)
{
    ledc_timer_config_t tcfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_1,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tcfg), TAG, "ledc timer");

    ledc_channel_config_t ccfg = {
        .gpio_num = SC_LCD_BACKLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_1,
        .duty = 0,
        .hpoint = 0,
        /* Backlight is active-low on this board (matches the Waveshare BSP). */
        .flags = { .output_invert = 1 },
    };
    return ledc_channel_config(&ccfg);
}

esp_err_t sc_board_display_init(void)
{
    esp_err_t err;

    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");

    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = SC_MIPI_LDO_CHAN,
        .voltage_mv = SC_MIPI_LDO_MV,
    };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &s_ldo), TAG, "ldo");

    esp_lcd_dsi_bus_config_t bus_cfg = EK79007_PANEL_BUS_DSI_2CH_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &s_dsi_bus), TAG, "dsi bus");

    esp_lcd_dbi_io_config_t dbi_cfg = EK79007_PANEL_IO_DBI_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi_bus, &dbi_cfg, &s_dbi_io), TAG, "dbi io");

    esp_lcd_dpi_panel_config_t dpi_cfg =
        EK79007_1024_600_PANEL_60HZ_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);
    dpi_cfg.num_fbs = 3;

    ek79007_vendor_config_t vendor_cfg = {
        .mipi_config = {
            .dsi_bus = s_dsi_bus,
            .dpi_config = &dpi_cfg,
            .lane_num = 2,
        },
    };
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = SC_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(s_dbi_io, &panel_cfg, &s_panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init");

    esp_err_t on_err = esp_lcd_panel_disp_on_off(s_panel, true);
    ESP_LOGI(TAG, "display on: %s", esp_err_to_name(on_err));

    s_vsync_sem = xSemaphoreCreateBinary();
    esp_lcd_dpi_panel_event_callbacks_t cbs = {
        .on_refresh_done = on_refresh_done,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, NULL),
                        TAG, "panel callbacks");

    err = esp_lcd_dpi_panel_get_frame_buffer(s_panel, 3, &s_fbs[0], &s_fbs[1], &s_fbs[2]);
    if (err == ESP_OK) {
        s_fb_count = 3;
    } else {
        ESP_LOGW(TAG, "3 framebuffers unavailable (%s), trying 2", esp_err_to_name(err));
        ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(s_panel, 2, &s_fbs[0], &s_fbs[1]),
                            TAG, "get fbs");
        s_fb_count = 2;
    }

    ESP_LOGI(TAG, "MIPI-DSI panel up: %dx%d, %d frame buffers",
             SC_PANEL_W, SC_PANEL_H, s_fb_count);

    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1023),
                        TAG, "backlight duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1),
                        TAG, "backlight update");
    ESP_LOGI(TAG, "backlight on (inverted PWM, 100%%)");
    return ESP_OK;
}

esp_err_t sc_board_touch_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = SC_I2C_NUM,
        .scl_io_num = SC_I2C_SCL,
        .sda_io_num = SC_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "i2c bus");

    esp_lcd_panel_io_i2c_config_t tp_io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    if (i2c_master_probe(s_i2c_bus, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, 100) == ESP_OK) {
        ESP_LOGI(TAG, "GT911 at 0x5D");
    } else if (i2c_master_probe(s_i2c_bus, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP, 100) == ESP_OK) {
        ESP_LOGI(TAG, "GT911 at 0x14");
        tp_io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP;
    } else {
        ESP_LOGE(TAG, "GT911 not found");
        return ESP_ERR_NOT_FOUND;
    }
    tp_io_cfg.scl_speed_hz = 400000;

    esp_lcd_panel_io_handle_t tp_io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_i2c_bus, &tp_io_cfg, &tp_io), TAG, "touch io");

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = SC_PANEL_W,
        .y_max = SC_PANEL_H,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 1,
            .mirror_y = 1,
        },
    };
    return esp_lcd_touch_new_i2c_gt911(tp_io, &tp_cfg, &s_touch);
}

esp_lcd_panel_handle_t sc_board_panel(void) { return s_panel; }
esp_lcd_touch_handle_t sc_board_touch(void) { return s_touch; }
void **sc_board_framebuffers(void) { return s_fbs; }
int sc_board_fb_count(void) { return s_fb_count; }
SemaphoreHandle_t sc_board_vsync_sem(void) { return s_vsync_sem; }
i2c_master_bus_handle_t sc_board_i2c_bus(void) { return s_i2c_bus; }
