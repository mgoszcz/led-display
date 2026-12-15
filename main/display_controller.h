#pragma once
#include "esp_err.h"
#include "graphics_types.h"
#include "display_types.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    DISPLAY_MODE_IDLE,
    DISPLAY_MODE_DEMO,
    DISPLAY_MODE_FRAME,
    DISPLAY_MODE_TEXT,
    DISPLAY_MODE_ANIMATION,
    DISPLAY_MODE_COLOR_FILL,
    DISPLAY_MODE_DISABLED,
} display_mode_t;

esp_err_t display_controller_init(uint16_t width, uint16_t height);
esp_err_t display_controller_display_frame_rgb888(const uint8_t *data, size_t len);
esp_err_t display_controller_start_demo(void);
esp_err_t display_controller_set_brightness(int brightness);
esp_err_t display_controller_display_text(const text_display_config_t *config);
esp_err_t display_controller_display_demo_image(const led_matrix_image_t *image);
esp_err_t display_controller_display_demo_animation(void);
display_mode_t display_controller_get_mode(void);
esp_err_t display_controller_display_animation(
    const uint8_t *data,
    size_t len,
    uint16_t width,
    uint16_t height,
    uint16_t frame_count,
    uint32_t frame_duration_ms,
    bool loop
);
esp_err_t display_controller_display_color(rgb_t color);
esp_err_t display_controller_disable_display(void);