#pragma once

#include "esp_err.h"
#include "display_types.h"

esp_err_t text_message_builder_build(const text_display_config_t *input_config, text_message_t *output_config);