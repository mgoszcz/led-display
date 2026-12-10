#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "graphics_types.h"
#include "text_config.h"

typedef struct {
    const char *text;
    rgb_t color;
} text_segment_t;

typedef struct {
    const text_segment_t *segments;
    size_t segment_count;
    uint32_t speed_ms;
    bool continuous;
} text_display_config_t;

typedef struct {
    size_t offset;
    size_t length;
    rgb_t color;
} text_message_segment_t;

typedef struct {
    char text[TEXT_MAX_CHARS + 1];
    text_message_segment_t segments[TEXT_MAX_SEGMENTS];
    size_t segment_count;
    uint32_t speed_ms;
    bool continuous;
} text_message_t;

typedef esp_err_t (*animation_get_frame_t)(
    uint16_t frame_index,
    rgb_t *out_pixels,
    uint16_t width,
    uint16_t height
);

// frame_count must be greater than 0,
// frame_duration_ms == 0 means default, 
// get_frame must not be NULL and must fill the out_pixels buffer with width * height pixels for the given frame_index.
// out_pixels must be a buffer not a pointer to a pointer, and must be large enough to hold width * height pixels.
// animations_source_t must live until animation_display_stop() returns or the animation finishes.
typedef struct {
    uint16_t frame_count;
    uint32_t frame_duration_ms;
    bool loop;
    animation_get_frame_t get_frame;
} animation_source_t;