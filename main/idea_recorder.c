#include "idea_recorder.h"

#include "bsp_audio.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "idea_store.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <stdio.h>

#define SAMPLE_RATE_HZ 16000
#define AUDIO_CHUNK_SAMPLES 512
#define MAX_RECORD_SECONDS 20
#define APP_QUEUE_DEPTH 8
#define STORAGE_QUEUE_DEPTH 16
#define WORKER_STACK_BYTES 4096
#define AUDIO_COMMAND_RECORD (1U << 0)
#define AUDIO_COMMAND_STOP   (1U << 1)
#define AUDIO_COMMAND_PLAY   (1U << 2)

typedef enum {
    APP_STATE_READY = 0,
    APP_STATE_STARTING,
    APP_STATE_RECORDING,
    APP_STATE_PLAYING,
    APP_STATE_ERROR,
} app_state_t;

typedef struct {
    bsp_btn_t button;
    bsp_btn_ev_t event;
} app_input_t;

typedef enum {
    STORE_BEGIN = 1,
    STORE_APPEND,
    STORE_FINISH,
    STORE_ABORT,
} store_command_t;

typedef struct {
    store_command_t command;
    idea_store_writer_t writer;
    size_t sample_count;
    int16_t samples[AUDIO_CHUNK_SAMPLES];
} store_message_t;

static const char *TAG = "idea_recorder";
static lv_obj_t *s_screen;
static lv_obj_t *s_state_label;
static lv_obj_t *s_count_label;
static lv_obj_t *s_hint_label;
static lv_obj_t *s_battery_label;
static QueueHandle_t s_input_queue;
static QueueHandle_t s_storage_queue;
static SemaphoreHandle_t s_storage_done;
static TaskHandle_t s_input_task;
static TaskHandle_t s_audio_task;
static TaskHandle_t s_storage_task;
static volatile app_state_t s_state;
static volatile bool s_audio_ready;
static volatile bool s_storage_ready;
static volatile uint32_t s_selected_id;
static volatile uint32_t s_idea_count;
static int s_battery_soc = -1;
static volatile esp_err_t s_storage_result;

static void update_ui(const char *state, const char *detail)
{
    if (!bsp_lvgl_lock(500)) return;
    if (s_state_label) lv_label_set_text(s_state_label, state);
    if (s_count_label) {
        lv_label_set_text_fmt(s_count_label, "IDEAS  %lu   /   #%06lu",
                              (unsigned long)s_idea_count,
                              (unsigned long)s_selected_id);
    }
    if (s_hint_label) lv_label_set_text(s_hint_label, detail);
    if (s_battery_label) {
        if (s_battery_soc >= 0 && s_battery_soc <= 100)
            lv_label_set_text_fmt(s_battery_label, "BAT %d%%", s_battery_soc);
        else lv_label_set_text(s_battery_label, "BAT --");
    }
    bsp_lvgl_unlock();
}

static lv_obj_t *create_label(lv_obj_t *parent, const char *text, uint32_t color,
                              const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

static void build_screen(int battery_soc)
{
    s_screen = lv_obj_create(NULL);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x081713), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_screen, 0, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);

    lv_obj_t *eyebrow = create_label(s_screen, "POCKET IDEA VAULT", 0x9BD5BD,
                                     &lv_font_montserrat_14);
    lv_obj_align(eyebrow, LV_ALIGN_TOP_LEFT, 18, 18);
    s_battery_label = create_label(s_screen, "BAT --", 0x9BD5BD, &lv_font_montserrat_14);
    lv_obj_align(s_battery_label, LV_ALIGN_TOP_RIGHT, -18, 18);
    s_battery_soc = battery_soc;

    lv_obj_t *card = lv_obj_create(s_screen);
    lv_obj_set_size(card, 204, 151);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, -3);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x10261F), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2E5947), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *dot = lv_obj_create(card);
    lv_obj_set_size(dot, 56, 56);
    lv_obj_align(dot, LV_ALIGN_TOP_MID, 0, 15);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0x54D69C), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dot, 0, 0);
    lv_obj_t *mic = create_label(dot, "MIC", 0x081713, &lv_font_montserrat_14);
    lv_obj_center(mic);

    s_state_label = create_label(card, "READY", 0xE4F5EA, &lv_font_montserrat_20);
    lv_obj_align(s_state_label, LV_ALIGN_TOP_MID, 0, 82);
    s_count_label = create_label(card, "IDEAS  0   /   #000000", 0x9BD5BD,
                                 &lv_font_montserrat_14);
    lv_obj_align(s_count_label, LV_ALIGN_BOTTOM_MID, 0, -14);

    s_hint_label = create_label(s_screen, "OK: RECORD / STOP     HOLD OK: PLAY",
                                 0xE4F5EA, &lv_font_montserrat_14);
    lv_obj_set_width(s_hint_label, 220);
    lv_label_set_long_mode(s_hint_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_hint_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_hint_label, LV_ALIGN_BOTTOM_MID, 0, -49);

    lv_obj_t *nav = create_label(s_screen, "UP / DOWN: BROWSE SAVED IDEAS",
                                 0x6F9A83, &lv_font_montserrat_12);
    lv_obj_align(nav, LV_ALIGN_BOTTOM_MID, 0, -22);

    if (battery_soc >= 0 && battery_soc <= 100)
        lv_label_set_text_fmt(s_battery_label, "BAT %d%%", battery_soc);
    lv_label_set_text_fmt(s_count_label, "IDEAS  %lu   /   #%06lu",
                          (unsigned long)s_idea_count,
                          (unsigned long)s_selected_id);
    lv_screen_load(s_screen);
}

static void button_callback(bsp_btn_t button, bsp_btn_ev_t event, void *user)
{
    (void)user;
    if (event != BSP_BTN_CLICK && event != BSP_BTN_LONG) return;
    const app_input_t input = { .button = button, .event = event };
    if (s_input_queue) (void)xQueueSend(s_input_queue, &input, 0);
}

static void set_app_state(app_state_t state, const char *label, const char *detail)
{
    s_state = state;
    update_ui(label, detail);
}

static bool send_store_command(store_command_t command, idea_store_writer_t *writer,
                               const int16_t *samples, size_t sample_count,
                               TickType_t wait)
{
    if (!s_storage_queue) return false;
    store_message_t message = { .command = command, .sample_count = sample_count };
    if (writer) message.writer = *writer;
    if (samples && sample_count)
        memcpy(message.samples, samples, sample_count * sizeof(samples[0]));
    return xQueueSend(s_storage_queue, &message, wait) == pdTRUE;
}

static void storage_worker(void *arg)
{
    (void)arg;
    idea_store_writer_t writer = {0};
    store_message_t message;
    for (;;) {
        if (xQueueReceive(s_storage_queue, &message, portMAX_DELAY) != pdTRUE) continue;
        switch (message.command) {
        case STORE_BEGIN:
            writer = message.writer;
            s_storage_result = ESP_OK;
            xSemaphoreGive(s_storage_done);
            break;
        case STORE_APPEND:
            s_storage_result = idea_store_append(&writer, message.samples,
                                                  message.sample_count * sizeof(int16_t));
            if (s_storage_result != ESP_OK) {
                idea_store_abort(&writer);
            }
            break;
        case STORE_FINISH:
            s_storage_result = idea_store_finish(&writer);
            xSemaphoreGive(s_storage_done);
            break;
        case STORE_ABORT:
            idea_store_abort(&writer);
            s_storage_result = ESP_FAIL;
            xSemaphoreGive(s_storage_done);
            break;
        default:
            break;
        }
    }
}

static void record_idea(void)
{
    if (!s_audio_ready || !s_storage_ready) {
        set_app_state(APP_STATE_ERROR, "NOT READY",
                      !s_audio_ready ? "AUDIO INPUT UNAVAILABLE" : "LOCAL STORAGE UNAVAILABLE");
        return;
    }

    const uint32_t idea_id = idea_store_last_id() + 1;
    idea_store_writer_t writer = {0};
    esp_err_t err = idea_store_begin(&writer, idea_id);
    if (err != ESP_OK) {
        set_app_state(APP_STATE_ERROR, "SAVE ERROR", "CHECK FREE SPACE AND TRY AGAIN");
        return;
    }
    if (bsp_audio_set_format(SAMPLE_RATE_HZ, 16, 1) != ESP_OK) {
        idea_store_abort(&writer);
        set_app_state(APP_STATE_ERROR, "AUDIO ERROR", "MICROPHONE FORMAT FAILED");
        return;
    }

    if (!s_storage_done || !s_storage_queue) {
        idea_store_abort(&writer);
        set_app_state(APP_STATE_ERROR, "STORAGE ERROR", "STORAGE WORKER NOT READY");
        return;
    }
    (void)xSemaphoreTake(s_storage_done, 0);
    if (!send_store_command(STORE_BEGIN, &writer, NULL, 0, 0)) {
        idea_store_abort(&writer);
        set_app_state(APP_STATE_ERROR, "STORAGE ERROR", "STORAGE QUEUE IS BUSY");
        return;
    }
    if (xSemaphoreTake(s_storage_done, pdMS_TO_TICKS(1000)) != pdTRUE ||
        s_storage_result != ESP_OK) {
        (void)send_store_command(STORE_ABORT, NULL, NULL, 0, pdMS_TO_TICKS(1000));
        set_app_state(APP_STATE_ERROR, "STORAGE ERROR", "STORAGE WORKER DID NOT START");
        return;
    }

    int16_t samples[AUDIO_CHUNK_SAMPLES];
    const size_t max_bytes = (size_t)SAMPLE_RATE_HZ * MAX_RECORD_SECONDS * sizeof(int16_t);
    size_t captured_bytes = 0;
    s_state = APP_STATE_RECORDING;
    update_ui("RECORDING", "SPEAK NOW  ·  OK TO SAVE");
    esp_err_t result = ESP_OK;
    while (captured_bytes < max_bytes) {
        if (s_storage_result != ESP_OK) {
            result = s_storage_result;
            break;
        }
        uint32_t command = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) == pdTRUE &&
            command == AUDIO_COMMAND_STOP) break;

        size_t sample_count = AUDIO_CHUNK_SAMPLES;
        const size_t remaining_samples = (max_bytes - captured_bytes) / sizeof(int16_t);
        if (remaining_samples < sample_count) sample_count = remaining_samples;
        if (bsp_audio_read(samples, sample_count * sizeof(samples[0])) != ESP_OK) {
            result = ESP_FAIL;
            break;
        }
        if (!send_store_command(STORE_APPEND, NULL, samples, sample_count, 0)) {
            result = ESP_ERR_NO_MEM;
            break;
        }
        captured_bytes += sample_count * sizeof(samples[0]);
    }

    if (result == ESP_OK && captured_bytes >= SAMPLE_RATE_HZ * sizeof(int16_t) / 2) {
        if (!send_store_command(STORE_FINISH, NULL, NULL, 0, pdMS_TO_TICKS(5000))) {
            result = ESP_ERR_TIMEOUT;
            (void)send_store_command(STORE_ABORT, NULL, NULL, 0, pdMS_TO_TICKS(5000));
            (void)xSemaphoreTake(s_storage_done, pdMS_TO_TICKS(5000));
        } else if (xSemaphoreTake(s_storage_done, pdMS_TO_TICKS(5000)) == pdTRUE) {
            result = s_storage_result;
        } else {
            result = ESP_ERR_TIMEOUT;
        }
    } else {
        (void)send_store_command(STORE_ABORT, NULL, NULL, 0, pdMS_TO_TICKS(5000));
        if (xSemaphoreTake(s_storage_done, pdMS_TO_TICKS(5000)) == pdTRUE)
            result = result == ESP_OK ? ESP_ERR_INVALID_SIZE : result;
        if (result == ESP_OK) result = ESP_ERR_INVALID_SIZE;
    }

    if (result == ESP_OK) {
        s_selected_id = idea_id;
        s_idea_count++;
        set_app_state(APP_STATE_READY, "IDEA SAVED", "VOICE CLIP STORED ON DEVICE");
    } else {
        set_app_state(APP_STATE_ERROR, "RECORD FAILED", "NO PARTIAL CLIP WAS KEPT");
        ESP_LOGE(TAG, "recording #%lu failed: %s", (unsigned long)idea_id,
                 esp_err_to_name(result));
    }
}

static void play_selected_idea(void)
{
    if (!s_audio_ready || s_selected_id == 0) {
        set_app_state(APP_STATE_READY, "NO IDEA", "RECORD A VOICE NOTE FIRST");
        return;
    }
    if (bsp_audio_set_format(SAMPLE_RATE_HZ, 16, 1) != ESP_OK) {
        set_app_state(APP_STATE_ERROR, "AUDIO ERROR", "PLAYBACK FORMAT FAILED");
        return;
    }
    FILE *file = NULL;
    if (idea_store_open_pcm(s_selected_id, &file) != ESP_OK) {
        set_app_state(APP_STATE_ERROR, "FILE MISSING", "SELECT ANOTHER IDEA");
        return;
    }

    int16_t samples[AUDIO_CHUNK_SAMPLES];
    bsp_audio_set_volume(65);
    set_app_state(APP_STATE_PLAYING, "PLAYING", "PRESS OK TO STOP PLAYBACK");
    bool failed = false;
    while (true) {
        const size_t count = fread(samples, sizeof(samples[0]), AUDIO_CHUNK_SAMPLES, file);
        if (count == 0) break;
        if (bsp_audio_write(samples, count * sizeof(samples[0])) != ESP_OK) {
            failed = true;
            break;
        }
        uint32_t command = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) == pdTRUE &&
            command == AUDIO_COMMAND_STOP) break;
    }
    fclose(file);
    set_app_state(failed ? APP_STATE_ERROR : APP_STATE_READY,
                  failed ? "PLAY FAILED" : "READY",
                  failed ? "AUDIO OUTPUT ERROR" : "OK: RECORD / STOP   ·   HOLD: PLAY");
}

static void audio_worker(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t command = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY) != pdTRUE) continue;
        if ((command & AUDIO_COMMAND_RECORD) && !(command & AUDIO_COMMAND_STOP)) record_idea();
        else if (command & AUDIO_COMMAND_RECORD)
            set_app_state(APP_STATE_READY, "READY", "RECORD CANCELLED");
        else if ((command & AUDIO_COMMAND_PLAY) && !(command & AUDIO_COMMAND_STOP))
            play_selected_idea();
    }
}

static void navigate_ideas(bsp_btn_t button)
{
    const uint32_t latest = idea_store_last_id();
    if (button == BSP_BTN_UP && s_selected_id > 1) s_selected_id--;
    else if (button == BSP_BTN_DOWN && s_selected_id < latest) s_selected_id++;
    update_ui(s_state == APP_STATE_ERROR ? "ERROR" : "READY",
              s_selected_id ? "HOLD OK TO PLAY   ·   OK TO RECORD" : "OK: RECORD YOUR FIRST IDEA");
}

static void input_worker(void *arg)
{
    (void)arg;
    app_input_t input;
    for (;;) {
        if (xQueueReceive(s_input_queue, &input, portMAX_DELAY) != pdTRUE) continue;
        if (s_state == APP_STATE_STARTING || s_state == APP_STATE_RECORDING ||
            s_state == APP_STATE_PLAYING) {
            if (input.button == BSP_BTN_OK)
                xTaskNotify(s_audio_task, AUDIO_COMMAND_STOP, eSetBits);
            continue;
        }
        if (input.button == BSP_BTN_UP || input.button == BSP_BTN_DOWN) {
            if (input.event == BSP_BTN_CLICK) navigate_ideas(input.button);
            continue;
        }
        if (input.button != BSP_BTN_OK) continue;
        if (!s_audio_task) {
            if (!s_audio_ready) update_ui("AUDIO OFFLINE", "MICROPHONE WORKER NOT READY");
            else update_ui("STORAGE OFFLINE", "LOCAL IDEA STORE NOT READY");
            continue;
        }
        if (input.event == BSP_BTN_CLICK) {
            s_state = APP_STATE_STARTING;
            update_ui("STARTING", "PREPARING MICROPHONE");
            xTaskNotify(s_audio_task, AUDIO_COMMAND_RECORD, eSetBits);
        } else if (input.event == BSP_BTN_LONG) {
            xTaskNotify(s_audio_task, AUDIO_COMMAND_PLAY, eSetBits);
        }
    }
}

esp_err_t idea_recorder_init(bool audio_ready, bool storage_ready, int battery_soc)
{
    s_audio_ready = audio_ready;
    s_storage_ready = storage_ready;
    s_battery_soc = battery_soc;
    s_state = APP_STATE_READY;
    s_idea_count = storage_ready ? idea_store_count() : 0;
    s_selected_id = storage_ready ? idea_store_last_id() : 0;

    s_input_queue = xQueueCreate(APP_QUEUE_DEPTH, sizeof(app_input_t));
    if (!s_input_queue) return ESP_ERR_NO_MEM;

    if (storage_ready) {
        s_storage_queue = xQueueCreate(STORAGE_QUEUE_DEPTH, sizeof(store_message_t));
        s_storage_done = xSemaphoreCreateBinary();
        if (!s_storage_queue || !s_storage_done ||
            xTaskCreate(storage_worker, "idea_store", WORKER_STACK_BYTES,
                        NULL, 4, &s_storage_task) != pdPASS) {
            if (s_storage_queue) vQueueDelete(s_storage_queue);
            if (s_storage_done) vSemaphoreDelete(s_storage_done);
            s_storage_queue = NULL;
            s_storage_done = NULL;
            s_storage_task = NULL;
            s_storage_ready = false;
        }
    }

    if (bsp_lvgl_lock(1000)) {
        build_screen(battery_soc);
        bsp_lvgl_unlock();
    } else {
        vQueueDelete(s_input_queue);
        s_input_queue = NULL;
        return ESP_ERR_TIMEOUT;
    }

    if (s_audio_ready && s_storage_ready &&
        xTaskCreate(audio_worker, "idea_audio", WORKER_STACK_BYTES,
                                   NULL, 5, &s_audio_task) != pdPASS) {
        s_audio_task = NULL;
        s_audio_ready = false;
    }
    if (xTaskCreate(input_worker, "idea_input", WORKER_STACK_BYTES,
                    NULL, 5, &s_input_task) != pdPASS) {
        s_input_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = bsp_button_init(button_callback, NULL);
    if (err != ESP_OK) ESP_LOGE(TAG, "button initialization failed: %s", esp_err_to_name(err));
    if (!s_audio_ready) update_ui("AUDIO OFFLINE", "MICROPHONE INITIALIZATION FAILED");
    else if (!s_storage_ready) update_ui("STORAGE OFFLINE", "LOCAL IDEA STORE NOT READY");
    return err;
}
