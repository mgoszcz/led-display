#include "image_store.h"
#include "wifi_app.h"
#include "http_server_app.h"
#include "display_controller.h"
#include "network_discovery.h"
#include "wifi_types.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include<stdbool.h>

#define DISPLAY_WIDTH 32
#define DISPLAY_HEIGHT 32

static bool s_display_setup_text_started = false;
static const char *TAG = "MAIN";
static const text_display_config_t display_ap_text = {
    .segment_count = 1,
    .segments = (text_segment_t[]) {
        { .text="Connect to SSID: LED-display-Setup. open: http://192.168.4.1", .color = {255, 255, 255} }
    },
    .speed_ms = 100
};

static esp_err_t handle_frame_upload(const uint8_t *data, size_t len)
{
    return display_controller_display_frame_rgb888(data, len);
}

static esp_err_t handle_demo_enable(void)
{
   return display_controller_start_demo();
}

static esp_err_t handle_brightness(int brightness)
{
    return display_controller_set_brightness(brightness);
}

static esp_err_t handle_text(const text_display_config_t *config)
{
    return display_controller_display_text(config);
}

static esp_err_t handle_demo_animation(void)
{
    return display_controller_display_demo_animation();
}

static esp_err_t handle_animation(
    const uint8_t *data,
    size_t len,
    uint16_t width,
    uint16_t height,
    uint16_t frame_count,
    uint32_t frame_duration_ms,
    bool loop
)
{
    return display_controller_display_animation(data, len, width, height, frame_count, frame_duration_ms, loop);
}

static esp_err_t wifi_connect_handler(const char *ssid, const char *password)
{
    return wifi_app_connect(ssid, password);
}

static esp_err_t wifi_get_status_handler(wifi_app_status_t *out_status) {
    return wifi_app_get_status(out_status);
}

static esp_err_t wifi_clear_data_handler(void) {
    return wifi_app_clear();
}

static esp_err_t wifi_switch_to_ap_handler(void) {
    return wifi_app_switch_to_ap();
}

static esp_err_t wifi_display_ap(void) {
    wifi_app_status_t current_status = {0};
    ESP_RETURN_ON_ERROR(wifi_app_get_status(&current_status), TAG, "Failed to get wifi status");
    if (s_display_setup_text_started && current_status.state == WIFI_APP_STATE_CONNECTED) {
        if (display_controller_get_mode() == DISPLAY_MODE_TEXT) {
            ESP_RETURN_ON_ERROR(display_controller_start_demo(), TAG, "Failed to start displaying demo");
        }
        s_display_setup_text_started = false;
        return ESP_OK;
    }
    if (!s_display_setup_text_started && current_status.state == WIFI_APP_STATE_SETUP) {
        ESP_RETURN_ON_ERROR(display_controller_display_text(&display_ap_text), TAG, "Failed to display Setup text");
        s_display_setup_text_started = true;
        return ESP_OK;
    }
    return ESP_OK;
}

static esp_err_t color_fill_handler(rgb_t color) {
    return display_controller_display_color(color);
}

static esp_err_t display_disable_handler(void) {
    return display_controller_disable_display();
}

void app_main(void)
{
    const led_matrix_image_t *heart_image = NULL;
    const led_matrix_image_t *smile_image = NULL;
    const led_matrix_image_t *lightning_image = NULL;
    int i = 0;
    TickType_t last_demo_tick = 0;
    bool demo_image_shown = false;

    ESP_ERROR_CHECK(display_controller_init(DISPLAY_WIDTH, DISPLAY_HEIGHT));
    
    ESP_ERROR_CHECK(wifi_app_start());
    ESP_ERROR_CHECK(http_server_app_start(
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT,
        handle_frame_upload,
        handle_demo_enable,
        handle_brightness,
        handle_text,
        handle_animation,
        handle_demo_animation,
        wifi_connect_handler,
        wifi_get_status_handler,
        wifi_clear_data_handler,
        wifi_switch_to_ap_handler,
        color_fill_handler,
        display_disable_handler
    ));
    ESP_ERROR_CHECK(esp_mdns_discovery_start());
    
    ESP_ERROR_CHECK(image_store_get("smile", &smile_image));
    ESP_ERROR_CHECK(image_store_get("lightning", &lightning_image));
    ESP_ERROR_CHECK(image_store_get("heart", &heart_image));
    const led_matrix_image_t *demo_images[3] = {heart_image, lightning_image, smile_image};

    const text_segment_t segments[] = {
        { .text="AAPL ", .color = {255, 255, 255} },
        { .text=" +1.24%", .color = {0, 255, 0} },
    };

    const text_display_config_t config = {
        .segments = segments,
        .segment_count = sizeof(segments) / sizeof(segments[0]),
        .speed_ms = 200,
        .continuous = true,
    };

ESP_ERROR_CHECK(display_controller_display_text(&config));

    while (1) {
        ESP_ERROR_CHECK(wifi_display_ap());

        if (display_controller_get_mode() == DISPLAY_MODE_DEMO) {
            TickType_t now = xTaskGetTickCount();
            if (!demo_image_shown || now - last_demo_tick >= pdMS_TO_TICKS(5000)) {
                ESP_ERROR_CHECK(display_controller_display_demo_image(demo_images[i]));
                demo_image_shown = true;
                i = (i + 1) % 3;
                last_demo_tick = now;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
