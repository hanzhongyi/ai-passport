#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t idea_recorder_init(bool audio_ready, bool storage_ready, int battery_soc);
