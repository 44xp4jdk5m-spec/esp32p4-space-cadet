#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_lcd_types.h"
#include "esp_lcd_touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t sc_board_display_init(void);
esp_err_t sc_board_touch_init(void);

esp_lcd_panel_handle_t sc_board_panel(void);
esp_lcd_touch_handle_t sc_board_touch(void);
void **sc_board_framebuffers(void);
int sc_board_fb_count(void);
SemaphoreHandle_t sc_board_vsync_sem(void);
i2c_master_bus_handle_t sc_board_i2c_bus(void);

#ifdef __cplusplus
}
#endif
