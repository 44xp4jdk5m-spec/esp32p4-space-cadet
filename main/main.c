/*
 * Space Cadet Pinball - ESP32-P4 (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B)
 *
 * C entry point: bring up the board, mount SPIFFS, then hand over to the
 * ported C++ engine which owns the display/PPA/touch pipeline.
 */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sc_port.h"
#include "sc_engine.h"

static const char *TAG = "space_cadet";

void app_main(void)
{
    ESP_LOGI(TAG, "Space Cadet Pinball booting on ESP32-P4");

    esp_err_t err = sc_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sc_port_init failed: %s (check flash/SPIFFS config)",
                 esp_err_to_name(err));
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    ESP_LOGI(TAG, "display + touch + spiffs ready, starting engine");

    /* Never returns. */
    sc_engine_start();
}
