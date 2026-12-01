#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    uint32_t idea_id;
    size_t pcm_bytes;
} idea_store_writer_t;

esp_err_t idea_store_init(void);
uint32_t idea_store_count(void);
uint32_t idea_store_last_id(void);
size_t idea_store_free_bytes(void);
esp_err_t idea_store_begin(idea_store_writer_t *writer, uint32_t idea_id);
esp_err_t idea_store_append(idea_store_writer_t *writer, const void *pcm, size_t bytes);
esp_err_t idea_store_finish(idea_store_writer_t *writer);
void idea_store_abort(idea_store_writer_t *writer);
esp_err_t idea_store_open_pcm(uint32_t idea_id, FILE **file);
