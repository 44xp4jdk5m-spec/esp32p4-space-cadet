#include "sc_port.h"
#include "sc_board.h"

#include <string.h>
#include <strings.h>
#include <dirent.h>
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_spiffs.h"

static const char *TAG = "sc_port";

esp_err_t sc_display_init(void);
esp_err_t sc_touch_start(void);
void sc_port_vsync_wait(uint32_t timeout_ms);

static esp_err_t spiffs_mount(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 8,
        .format_if_mount_failed = true,
    };

    esp_err_t err = esp_vfs_spiffs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(err));
        return err;
    }

    size_t total = 0, used = 0;
    err = esp_spiffs_info("storage", &total, &used);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "SPIFFS: %u/%u bytes used at /spiffs",
                 (unsigned)used, (unsigned)total);
    }
    return ESP_OK;
}

esp_err_t sc_port_init(void)
{
    ESP_RETURN_ON_ERROR(spiffs_mount(), TAG, "spiffs");
    ESP_RETURN_ON_ERROR(sc_board_display_init(), TAG, "display");
    ESP_RETURN_ON_ERROR(sc_display_init(), TAG, "ppa");
    ESP_RETURN_ON_ERROR(sc_board_touch_init(), TAG, "touch");
    ESP_RETURN_ON_ERROR(sc_touch_start(), TAG, "touch task");
    return ESP_OK;
}

uint32_t sc_port_millis(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

/* ----------------------------------------------------------------------
 * SPIFFS filename index.
 *
 * The engine probes every referenced .WAV at table load, and a negative
 * lookup on a 16 MB SPIFFS costs ~0.7 s. components/sc_port/CMakeLists.txt
 * generates the payload name list at build time, so misses are free.
 * -------------------------------------------------------------------- */
#ifdef __has_include
#  if __has_include("sc_spiffs_files.h")
#    include "sc_spiffs_files.h"
#  endif
#endif

bool sc_port_file_exists(const char *path)
{
    if (!path) {
        return false;
    }

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

#ifdef SC_SPIFFS_FILE_COUNT
    for (int i = 0; i < SC_SPIFFS_FILE_COUNT; i++) {
        const char *entry = strrchr(sc_spiffs_files[i], '/');
        entry = entry ? entry + 1 : sc_spiffs_files[i];
        if (strcasecmp(entry, base) == 0) {
            return true;
        }
    }
    return false;
#else
    /* Fallback when the generated header is unavailable: scan once. */
    static char names[256][64];
    static int count = -1;
    if (count < 0) {
        count = 0;
        const char *dirs[] = { "/spiffs", "/spiffs/sound" };
        for (int d = 0; d < 2; d++) {
            DIR *dp = opendir(dirs[d]);
            if (!dp) {
                continue;
            }
            struct dirent *e;
            while ((e = readdir(dp)) != NULL && count < 256) {
                if (e->d_type == DT_DIR) {
                    continue;
                }
                strncpy(names[count], e->d_name, 63);
                names[count][63] = 0;
                count++;
            }
            closedir(dp);
        }
        ESP_LOGI(TAG, "file cache: %d entries", count);
    }
    for (int i = 0; i < count; i++) {
        if (strcasecmp(names[i], base) == 0) {
            return true;
        }
    }
    return false;
#endif
}

const char *sc_port_resolve_path(const char *path, char *out, size_t out_len)
{
    if (!path || !out || out_len == 0) {
        return path;
    }

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

#ifdef SC_SPIFFS_FILE_COUNT
    for (int i = 0; i < SC_SPIFFS_FILE_COUNT; i++) {
        const char *entry = strrchr(sc_spiffs_files[i], '/');
        entry = entry ? entry + 1 : sc_spiffs_files[i];
        if (strcasecmp(entry, base) == 0) {
            snprintf(out, out_len, "/spiffs/%s", sc_spiffs_files[i]);
            return out;
        }
    }
#endif
    snprintf(out, out_len, "%s", path);
    return out;
}

void sc_port_delay_ms(uint32_t ms)
{
    esp_rom_delay_us(ms * 1000);
}
