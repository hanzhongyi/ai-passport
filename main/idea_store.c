#include "idea_store.h"

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include <dirent.h>
#include <inttypes.h>
#include <string.h>
#include <unistd.h>

#define IDEA_STORE_BASE "/spiffs"
#define IDEA_STORE_PARTITION "idea_store"
#define IDEA_STORE_MAX_PCM_BYTES (20U * 16000U * sizeof(int16_t))
#define WAV_HEADER_BYTES 44U

static const char *TAG = "idea_store";
static bool s_mounted;

static void make_path(char *path, size_t size, uint32_t idea_id, const char *suffix)
{
    snprintf(path, size, IDEA_STORE_BASE "/idea-%06" PRIu32 "%s", idea_id, suffix);
}

static bool write_wav_header(FILE *file, uint32_t pcm_bytes)
{
    uint8_t h[WAV_HEADER_BYTES] = {0};
    const uint32_t riff_size = pcm_bytes + 36;
    const uint32_t sample_rate = 16000;
    const uint32_t byte_rate = sample_rate * 2;
    const uint16_t block_align = 2;
    const uint16_t bits_per_sample = 16;
    memcpy(h, "RIFF", 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    memcpy(h + 36, "data", 4);
    h[4] = (uint8_t)riff_size;
    h[5] = (uint8_t)(riff_size >> 8);
    h[6] = (uint8_t)(riff_size >> 16);
    h[7] = (uint8_t)(riff_size >> 24);
    h[16] = 16;                 // PCM fmt chunk size
    h[20] = 1;                  // PCM format
    h[22] = 1;                  // mono
    h[24] = (uint8_t)sample_rate;
    h[25] = (uint8_t)(sample_rate >> 8);
    h[26] = (uint8_t)(sample_rate >> 16);
    h[27] = (uint8_t)(sample_rate >> 24);
    h[28] = (uint8_t)byte_rate;
    h[29] = (uint8_t)(byte_rate >> 8);
    h[30] = (uint8_t)(byte_rate >> 16);
    h[31] = (uint8_t)(byte_rate >> 24);
    h[32] = (uint8_t)block_align;
    h[34] = (uint8_t)bits_per_sample;
    h[40] = (uint8_t)pcm_bytes;
    h[41] = (uint8_t)(pcm_bytes >> 8);
    h[42] = (uint8_t)(pcm_bytes >> 16);
    h[43] = (uint8_t)(pcm_bytes >> 24);
    return fseek(file, 0, SEEK_SET) == 0 &&
           fwrite(h, 1, sizeof(h), file) == sizeof(h) && fflush(file) == 0;
}

static bool parse_idea_id(const char *name, uint32_t *idea_id)
{
    unsigned long parsed = 0;
    char tail = '\0';
    if (sscanf(name, "idea-%6lu.wav%c", &parsed, &tail) != 1 || parsed == 0 ||
        parsed > UINT32_MAX) return false;
    *idea_id = (uint32_t)parsed;
    return true;
}

static void remove_incomplete_records(void)
{
    DIR *dir = opendir(IDEA_STORE_BASE);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        const size_t len = strlen(entry->d_name);
        if (len == 15 && strncmp(entry->d_name, "idea-", 5) == 0 &&
            strcmp(entry->d_name + 11, ".tmp") == 0) {
            char path[48];
            snprintf(path, sizeof(path), IDEA_STORE_BASE "/%s", entry->d_name);
            if (unlink(path) == 0) ESP_LOGW(TAG, "removed interrupted clip: %s", entry->d_name);
        }
    }
    closedir(dir);
}

static bool partition_is_blank(void)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, IDEA_STORE_PARTITION);
    if (!partition) return false;
    uint8_t block[512];
    for (size_t offset = 0; offset < partition->size; offset += sizeof(block)) {
        const size_t count = partition->size - offset < sizeof(block)
                           ? partition->size - offset : sizeof(block);
        if (esp_partition_read(partition, offset, block, count) != ESP_OK) return false;
        for (size_t i = 0; i < count; i++) {
            if (block[i] != 0xFF) return false;
        }
    }
    return true;
}

esp_err_t idea_store_init(void)
{
    if (s_mounted) return ESP_OK;
    esp_vfs_spiffs_conf_t conf = {
        .base_path = IDEA_STORE_BASE,
        .partition_label = IDEA_STORE_PARTITION,
        .max_files = 5,
        .format_if_mount_failed = false,
    };
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    if (err != ESP_OK && partition_is_blank() &&
        esp_spiffs_format(IDEA_STORE_PARTITION) == ESP_OK) {
        err = esp_vfs_spiffs_register(&conf);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(err));
        return err;
    }
    s_mounted = true;
    remove_incomplete_records();
    size_t total = 0, used = 0;
    err = esp_spiffs_info(IDEA_STORE_PARTITION, &total, &used);
    if (err == ESP_OK) ESP_LOGI(TAG, "idea store mounted: %u/%u bytes used",
                                (unsigned)used, (unsigned)total);
    return err;
}

uint32_t idea_store_count(void)
{
    if (!s_mounted) return 0;
    DIR *dir = opendir(IDEA_STORE_BASE);
    if (!dir) return 0;
    uint32_t count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        uint32_t id = 0;
        if (parse_idea_id(entry->d_name, &id)) count++;
    }
    closedir(dir);
    return count;
}

uint32_t idea_store_last_id(void)
{
    if (!s_mounted) return 0;
    DIR *dir = opendir(IDEA_STORE_BASE);
    if (!dir) return 0;
    uint32_t latest = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        uint32_t id = 0;
        if (parse_idea_id(entry->d_name, &id) && id > latest) latest = id;
    }
    closedir(dir);
    return latest;
}

size_t idea_store_free_bytes(void)
{
    size_t total = 0, used = 0;
    if (!s_mounted || esp_spiffs_info(IDEA_STORE_PARTITION, &total, &used) != ESP_OK ||
        used >= total) return 0;
    return total - used;
}

esp_err_t idea_store_begin(idea_store_writer_t *writer, uint32_t idea_id)
{
    if (!writer || !s_mounted || idea_id == 0 || idea_id > 999999) return ESP_ERR_INVALID_ARG;
    memset(writer, 0, sizeof(*writer));
    if (idea_store_free_bytes() < WAV_HEADER_BYTES + 4096) return ESP_ERR_NO_MEM;

    char path[48];
    make_path(path, sizeof(path), idea_id, ".tmp");
    FILE *file = fopen(path, "wb+");
    if (!file) return ESP_FAIL;
    uint8_t header[WAV_HEADER_BYTES] = {0};
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header)) {
        fclose(file);
        unlink(path);
        return ESP_FAIL;
    }
    writer->file = file;
    writer->idea_id = idea_id;
    return ESP_OK;
}

esp_err_t idea_store_append(idea_store_writer_t *writer, const void *pcm, size_t bytes)
{
    if (!writer || !writer->file || (!pcm && bytes)) return ESP_ERR_INVALID_ARG;
    if (bytes > IDEA_STORE_MAX_PCM_BYTES - writer->pcm_bytes) return ESP_ERR_INVALID_SIZE;
    if (fwrite(pcm, 1, bytes, writer->file) != bytes) return ESP_FAIL;
    writer->pcm_bytes += bytes;
    return ESP_OK;
}

esp_err_t idea_store_finish(idea_store_writer_t *writer)
{
    if (!writer || !writer->file) return ESP_ERR_INVALID_ARG;
    FILE *file = writer->file;
    const bool header_ok = writer->pcm_bytes > 0 &&
                           write_wav_header(file, (uint32_t)writer->pcm_bytes);
    const bool close_ok = fclose(file) == 0;
    writer->file = NULL;
    if (!header_ok || !close_ok) {
        char path[48];
        make_path(path, sizeof(path), writer->idea_id, ".tmp");
        unlink(path);
        memset(writer, 0, sizeof(*writer));
        return ESP_FAIL;
    }
    char temporary_path[48], final_path[48];
    make_path(temporary_path, sizeof(temporary_path), writer->idea_id, ".tmp");
    make_path(final_path, sizeof(final_path), writer->idea_id, ".wav");
    if (rename(temporary_path, final_path) != 0) {
        unlink(temporary_path);
        memset(writer, 0, sizeof(*writer));
        return ESP_FAIL;
    }
    writer->pcm_bytes = 0;
    return ESP_OK;
}

void idea_store_abort(idea_store_writer_t *writer)
{
    if (!writer) return;
    if (writer->file) fclose(writer->file);
    if (writer->idea_id) {
        char path[48];
        make_path(path, sizeof(path), writer->idea_id, ".tmp");
        unlink(path);
    }
    memset(writer, 0, sizeof(*writer));
}

esp_err_t idea_store_open_pcm(uint32_t idea_id, FILE **file)
{
    if (!s_mounted || !file || idea_id == 0) return ESP_ERR_INVALID_ARG;
    char path[48];
    make_path(path, sizeof(path), idea_id, ".wav");
    FILE *wav = fopen(path, "rb");
    if (!wav) return ESP_ERR_NOT_FOUND;
    uint8_t header[WAV_HEADER_BYTES];
    if (fread(header, 1, sizeof(header), wav) != sizeof(header) ||
        memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVEfmt ", 8) != 0 ||
        header[16] != 16 || header[17] != 0 || header[20] != 1 || header[21] != 0 ||
        memcmp(header + 36, "data", 4) != 0 ||
        header[22] != 1 || header[23] != 0 || header[24] != 0x80 || header[25] != 0x3e ||
        header[26] != 0 || header[27] != 0 || header[34] != 16 || header[35] != 0 ||
        fseek(wav, WAV_HEADER_BYTES, SEEK_SET) != 0) {
        fclose(wav);
        return ESP_FAIL;
    }
    const uint32_t riff_bytes = (uint32_t)header[4] | ((uint32_t)header[5] << 8) |
                                ((uint32_t)header[6] << 16) | ((uint32_t)header[7] << 24);
    const uint32_t data_bytes = (uint32_t)header[40] | ((uint32_t)header[41] << 8) |
                                ((uint32_t)header[42] << 16) | ((uint32_t)header[43] << 24);
    if (riff_bytes != data_bytes + 36 || fseek(wav, 0, SEEK_END) != 0 ||
        ftell(wav) != (long)(WAV_HEADER_BYTES + data_bytes) ||
        fseek(wav, WAV_HEADER_BYTES, SEEK_SET) != 0) {
        fclose(wav);
        return ESP_FAIL;
    }
    *file = wav;
    return ESP_OK;
}
