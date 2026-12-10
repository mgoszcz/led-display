#include "text_message_builder.h"
#include <stddef.h>
#include <string.h>
#include "text_config.h"
#include "esp_log.h"

static const char *TAG = "TEXT_MESSAGE_BUILDER";

esp_err_t text_message_builder_build(const text_display_config_t *input_config, text_message_t *output_config) {
    if (input_config == NULL) {
        ESP_LOGE(TAG, "Text display config is NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (output_config == NULL) {
        ESP_LOGE(TAG, "Text message is NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (input_config->segment_count == 0 || input_config->segment_count > TEXT_MAX_SEGMENTS) {
        ESP_LOGE(TAG, "Invalid segments count");
        return ESP_ERR_INVALID_ARG;
    }
    if (input_config->segments == NULL) {
        ESP_LOGE(TAG, "segments cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    size_t used = 0;
    for (size_t i = 0; i < input_config->segment_count; i++) {
        text_segment_t current_segment = input_config->segments[i];
        if (current_segment.text == NULL) {
            ESP_LOGE(TAG, "Segment text cannot be NULL");
            return ESP_ERR_INVALID_ARG;
        }
        size_t length = strlen(current_segment.text);
        if (length == 0) {
            ESP_LOGE(TAG, "segment text cannot be empty");
            return ESP_ERR_INVALID_ARG;
        }
        const char *part = current_segment.text;
        output_config->segments[i].color = current_segment.color;
        output_config->segments[i].offset = used;
        output_config->segments[i].length = length;
        if (length > TEXT_MAX_CHARS - used) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(output_config->text + used, part, length);
        used += length;
        output_config->text[used] = '\0';
    }
    output_config->continuous = input_config->continuous;
    output_config->segment_count = input_config->segment_count;
    output_config->speed_ms = input_config->speed_ms;
    return ESP_OK;
}