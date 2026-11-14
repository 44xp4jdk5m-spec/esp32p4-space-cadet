/*
 * Audio backend: ES8311 codec + NS4150B PA over I2S.
 *
 *  ESP32-P4 I2S1 master -> ES8311 DAC -> PA (GPIO53) -> speaker
 *  MCLK GPIO13, BCLK GPIO12, WS GPIO10, DOUT GPIO9, DIN GPIO11
 */
#include "sc_port.h"
#include "sc_board.h"

#include <string.h>
#include <math.h>
#include "esp_log.h"
#include "esp_check.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

static const char *TAG = "sc_audio";

#define SC_I2S_PORT       I2S_NUM_1
#define SC_AUDIO_RATE     48000
#define SC_PA_GPIO        GPIO_NUM_53

#define SC_I2S_MCLK       GPIO_NUM_13
#define SC_I2S_BCLK       GPIO_NUM_12
#define SC_I2S_WS         GPIO_NUM_10
#define SC_I2S_DOUT       GPIO_NUM_9
#define SC_I2S_DIN        GPIO_NUM_11

static i2s_chan_handle_t s_tx;
static esp_codec_dev_handle_t s_spk;
static bool s_ready;

esp_err_t sc_audio_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(SC_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "i2s channel");

    i2s_std_gpio_config_t gpio_cfg = {
        .mclk = SC_I2S_MCLK,
        .bclk = SC_I2S_BCLK,
        .ws = SC_I2S_WS,
        .dout = SC_I2S_DOUT,
        .din = SC_I2S_DIN,
        .invert_flags = {
            .mclk_inv = false,
            .bclk_inv = false,
            .ws_inv = false,
        },
    };
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SC_AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                       I2S_SLOT_MODE_STEREO),
        .gpio_cfg = gpio_cfg,
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "i2s std");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "i2s enable");

    i2c_master_bus_handle_t i2c_bus = sc_board_i2c_bus();
    ESP_RETURN_ON_FALSE(i2c_bus != NULL, ESP_ERR_INVALID_STATE, TAG, "i2c bus missing");

    audio_codec_i2s_cfg_t i2s_if_cfg = {
        .port = SC_I2S_PORT,
        .rx_handle = NULL,
        .tx_handle = s_tx,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_if_cfg);
    ESP_RETURN_ON_FALSE(data_if != NULL, ESP_ERR_NO_MEM, TAG, "codec data if");

    audio_codec_i2c_cfg_t i2c_if_cfg = {
        .port = 1,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_if_cfg);
    ESP_RETURN_ON_FALSE(ctrl_if != NULL, ESP_ERR_NO_MEM, TAG, "codec ctrl if");

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    ESP_RETURN_ON_FALSE(gpio_if != NULL, ESP_ERR_NO_MEM, TAG, "codec gpio if");

    es8311_codec_cfg_t es_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = SC_PA_GPIO,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = {
            .pa_voltage = 5.0,
            .codec_dac_voltage = 3.3,
        },
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es_cfg);
    ESP_RETURN_ON_FALSE(codec_if != NULL, ESP_ERR_NO_MEM, TAG, "es8311");

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_spk = esp_codec_dev_new(&dev_cfg);
    ESP_RETURN_ON_FALSE(s_spk != NULL, ESP_ERR_NO_MEM, TAG, "codec dev");

    esp_codec_dev_sample_info_t fs = {
        .sample_rate = SC_AUDIO_RATE,
        .channel = 2,
        .bits_per_sample = 16,
    };
    ESP_RETURN_ON_ERROR(esp_codec_dev_open(s_spk, &fs), TAG, "codec open");
    esp_codec_dev_set_out_vol(s_spk, 70);

    s_ready = true;
    ESP_LOGI(TAG, "ES8311 ready: %d Hz, 16-bit stereo, PA GPIO%d",
             SC_AUDIO_RATE, SC_PA_GPIO);

    /* Short boot chirp: proves I2S + codec + PA without game assets. */
    {
        enum { FRAMES = SC_AUDIO_RATE / 5 };
        int16_t *beep = (int16_t *)malloc(FRAMES * 2 * sizeof(int16_t));
        if (beep) {
            for (int i = 0; i < FRAMES; i++) {
                /* fade in/out to avoid clicks */
                float env = 1.0f;
                if (i < 400) env = i / 400.0f;
                if (i > FRAMES - 400) env = (FRAMES - i) / 400.0f;
                int16_t v = (int16_t)(sinf(2.0f * (float)M_PI * 880.0f * i /
                                           SC_AUDIO_RATE) * 6000.0f * env);
                beep[i * 2] = v;
                beep[i * 2 + 1] = v;
            }
            esp_codec_dev_write(s_spk, beep, FRAMES * 2 * sizeof(int16_t));
            free(beep);
        }
    }

    return ESP_OK;
}

esp_err_t sc_audio_write(const void *data, int bytes)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_codec_dev_write(s_spk, (void *)data, bytes);
}

void sc_audio_set_volume(int percent)
{
    if (!s_ready) {
        return;
    }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    esp_codec_dev_set_out_vol(s_spk, percent);
}
