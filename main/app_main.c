#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "esp_log.h"
#include "idea_recorder.h"
#include "idea_store.h"

static const char *TAG = "app_main";

void app_main(void)
{
    esp_err_t i2c_err = bsp_i2c_init();
    if (i2c_err != ESP_OK) ESP_LOGW(TAG, "I2C init failed: %s", esp_err_to_name(i2c_err));

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display initialization failed; app cannot continue");
        return;
    }
    bsp_display_backlight(100);

    const bool battery_ready = bsp_battery_init() == ESP_OK;
    const int battery_soc = battery_ready ? bsp_battery_soc() : -1;
    const bool audio_ready = bsp_audio_init() == ESP_OK;
    const bool storage_ready = idea_store_init() == ESP_OK;
    const esp_err_t app_err = idea_recorder_init(audio_ready, storage_ready, battery_soc);
    if (app_err != ESP_OK) {
        ESP_LOGE(TAG, "application initialization incomplete: %s", esp_err_to_name(app_err));
    }
    ESP_LOGI(TAG, "Idea recorder ready: audio=%d storage=%d battery=%d",
             audio_ready, storage_ready, battery_ready);
}
