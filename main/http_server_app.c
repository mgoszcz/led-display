#include "http_server_app.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include <stdlib.h>
#include "cJSON.h"
#include <stdio.h>
#include "display_config.h"
#include "text_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"


#define TEXT_JSON_MAX_LEN 8192
#define COLOR_BODY_MAX_LEN 128

static const char *TAG = "HTTP_SERVER_APP";
static httpd_handle_t s_server = NULL;
static http_frame_handler_t s_frame_handler = NULL;
static http_demo_handler_t s_demo_handler = NULL;
static http_brightness_handler_t s_brightness_handler = NULL;
static http_text_handler_t s_text_handler = NULL;
static http_demo_animation_handler_t s_demo_animation_handler = NULL;
static http_animation_handler_t s_animation_handler = NULL;
static http_wifi_connect_handler_t s_wifi_connect_handler = NULL;
static http_wifi_get_status_handler_t s_wifi_get_status_handler = NULL;
static http_wifi_clear_handler_t s_wifi_clear_handler = NULL;
static http_wifi_switch_to_ap_handler_t s_wifi_switch_to_ap_handler = NULL;
static http_fill_color_handler_t s_fill_color_handler = NULL;
static http_display_disable_handler_t s_display_disable_handler = NULL;
static uint32_t s_frame_size_bytes;
static uint16_t s_width;
static uint16_t s_height;
static uint8_t s_animation_upload_buffer[UPLOADED_ANIMATION_MAX_PIXELS * 3];
static uint8_t s_frame_upload_buffer[DISPLAY_MAX_PIXELS * 3];
static char s_text_json_buffer[TEXT_JSON_MAX_LEN + 1];
static char s_fill_color_json_buffer[COLOR_BODY_MAX_LEN + 1];

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
extern const char style_css_start[] asm("_binary_style_css_start");
extern const char style_css_end[] asm("_binary_style_css_end");
extern const char script_js_start[] asm("_binary_app_js_start");
extern const char script_js_end[] asm("_binary_app_js_end");

static const char *wifi_state_to_string(wifi_app_state_t state)
{
    switch (state) {
        case WIFI_APP_STATE_STOPPED:      return "stopped";
        case WIFI_APP_STATE_CONNECTING:   return "connecting";
        case WIFI_APP_STATE_CONNECTED:    return "connected";
        case WIFI_APP_STATE_DISCONNECTED: return "disconnected";
        case WIFI_APP_STATE_SETUP:        return "setup";
        case WIFI_APP_STATE_RESETTING:    return "resetting";
        case WIFI_APP_STATE_ERROR:        return "error";
        default:                         return "unknown";
    }
}

static void set_cors_headers(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
}

static esp_err_t index_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=UTF-8");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

static esp_err_t style_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/css; charset=UTF-8");
    return httpd_resp_send(req, style_css_start, style_css_end - style_css_start);
}

static esp_err_t script_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "application/javascript; charset=UTF-8");
    return httpd_resp_send(req, script_js_start, script_js_end - script_js_start);
}

static esp_err_t options_handler(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t health_check_handler(httpd_req_t *req) {
    set_cors_headers(req);
    const char *response = "OK";
    httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t get_display_handler(httpd_req_t *req) {
    set_cors_headers(req);
    char response[64];

    int written = snprintf(
        response,
        sizeof(response),
        "{\"width\":%d,\"height\":%d}",
        s_width,
        s_height
    );

    if (written < 0 || written >= sizeof(response)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "JSON response too large");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);

    return ESP_OK;
}

static esp_err_t frame_draw_handler(httpd_req_t *req) {
    set_cors_headers(req);

    if (req->content_len != s_frame_size_bytes) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }
    if (s_frame_size_bytes > sizeof(s_frame_upload_buffer)) {
 
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Frame exceeds buffer capacity"
        );
    }
    size_t received_total = 0;

    while (received_total < s_frame_size_bytes) {
        int received = httpd_req_recv(
            req,
            (char *)s_frame_upload_buffer + received_total,
            s_frame_size_bytes - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive request body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    esp_err_t err = s_frame_handler(s_frame_upload_buffer, s_frame_size_bytes);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to handle frame");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    return ESP_OK;
}

static esp_err_t demo_enable_handler(httpd_req_t *req) {
    set_cors_headers(req);

    esp_err_t err = s_demo_handler();
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to enable demo");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    return ESP_OK;
}

static esp_err_t brightness_handler(httpd_req_t *req) {
    set_cors_headers(req);

    if (req->content_len == 0 || req->content_len > 3) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid brightness length");
        return ESP_FAIL;
    }

    // The largest valid brightness text is "100", plus one byte for the string terminator.
    char body[4] = {0};

    size_t received_total = 0;

    while (received_total < req->content_len) {
        int received = httpd_req_recv(
            req,
            body + received_total,
            req->content_len - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    // httpd_req_recv() reads raw bytes, so terminate the buffer before using string functions.
    body[received_total] = '\0';

    char *end = NULL;
    long value = strtol(body, &end, 10);

    if (*end != '\0' || value < 0 || value > 100) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid brightness value");
        return ESP_FAIL;
    }
    esp_err_t err = s_brightness_handler((uint8_t)value);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to set brightness");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    return ESP_OK;
}

static esp_err_t text_handler(httpd_req_t *req) {
    set_cors_headers(req);

    if (req->content_len == 0 || req->content_len > TEXT_JSON_MAX_LEN) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON length");
        return ESP_FAIL;
    }

    size_t received_total = 0;

    while (received_total < req->content_len) {
        int received = httpd_req_recv(
            req,
            s_text_json_buffer + received_total,
            req->content_len - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    // Null-terminate the string
    s_text_json_buffer[received_total] = '\0';

    cJSON *root = cJSON_Parse(s_text_json_buffer);
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    text_segment_t segments[TEXT_MAX_SEGMENTS] = {0};
    size_t segments_count = 0;

    cJSON *text_json = cJSON_GetObjectItemCaseSensitive(root, "text");
    if (text_json != NULL) {
        if (!cJSON_IsString(text_json) || text_json->valuestring == NULL) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing text");
            return ESP_FAIL;
        }
        size_t text_len = strlen(text_json->valuestring);
        if (text_len > TEXT_MAX_CHARS) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Text exceeds characters limit");
            return ESP_FAIL;
        }
        segments[0].text = text_json->valuestring;
        segments_count = 1;
    }


    uint32_t speed_ms = 100;

    cJSON *speed_json = cJSON_GetObjectItemCaseSensitive(root, "speedMs");
    if (speed_json != NULL) {
        if (!cJSON_IsNumber(speed_json) || speed_json->valueint < 10 || speed_json->valueint > 5000) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid speedMs");
            return ESP_FAIL;
        }

        speed_ms = (uint32_t)speed_json->valueint;
    }

    bool continuous = false;
    cJSON *continuous_json = cJSON_GetObjectItemCaseSensitive(root, "continuous");
    if (continuous_json != NULL) {
        if (!cJSON_IsBool(continuous_json)) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid continous");
            return ESP_FAIL;
        }
        continuous = cJSON_IsTrue(continuous_json);
    }

    rgb_t color = {255, 255, 255};

    cJSON *color_json = cJSON_GetObjectItemCaseSensitive(root, "color");
    if (color_json != NULL) {
        cJSON *r_json = cJSON_GetObjectItemCaseSensitive(color_json, "r");
        cJSON *g_json = cJSON_GetObjectItemCaseSensitive(color_json, "g");
        cJSON *b_json = cJSON_GetObjectItemCaseSensitive(color_json, "b");

        if (!cJSON_IsNumber(r_json) || !cJSON_IsNumber(g_json) || !cJSON_IsNumber(b_json) ||
            r_json->valueint < 0 || r_json->valueint > 255 ||
            g_json->valueint < 0 || g_json->valueint > 255 ||
            b_json->valueint < 0 || b_json->valueint > 255) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid color");
            return ESP_FAIL;
        }

        color = (rgb_t){
            .r = (uint8_t)r_json->valueint,
            .g = (uint8_t)g_json->valueint,
            .b = (uint8_t)b_json->valueint,
        };
    }

    if (segments[0].text != NULL && strlen(segments[0].text) > 0) {
        segments[0].color = color;
    }

    cJSON *segments_json = cJSON_GetObjectItemCaseSensitive(root, "segments");
    if (segments_json != NULL) {
        if (text_json != NULL) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Cannot specify both text and segments");
            return ESP_FAIL;
        }
        if (!cJSON_IsArray(segments_json)) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "segments must be an array");
            return ESP_FAIL;
        }
        if (cJSON_GetArraySize(segments_json) > TEXT_MAX_SEGMENTS) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Segments count exceeds limit");
            return ESP_FAIL;
        }
        if (cJSON_GetArraySize(segments_json) == 0) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Segments array empty");
            return ESP_FAIL;
        }

        cJSON *segment = NULL;
        cJSON_ArrayForEach(segment, segments_json) {
            rgb_t color = {255, 255, 255};
            cJSON *text_segment_json = cJSON_GetObjectItemCaseSensitive(segment, "text");
            if (text_segment_json == NULL || text_segment_json->valuestring == NULL) {
                cJSON_Delete(root);
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing text in segment");
                return ESP_FAIL;
            }
            if (!cJSON_IsString(text_segment_json)) {
                cJSON_Delete(root);
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid text format");
                return ESP_FAIL;
            }
            const char *part = text_segment_json->valuestring;
            size_t part_len = strlen(part);
            if (part_len == 0) {
                cJSON_Delete(root);
                return httpd_resp_send_err(
                    req, HTTPD_400_BAD_REQUEST, "Segment text must not be empty"
                );
            }
            cJSON *segment_color_json = cJSON_GetObjectItemCaseSensitive(segment, "color");
            if (segment_color_json != NULL) {
                cJSON *r_json = cJSON_GetObjectItemCaseSensitive(segment_color_json, "r");
                cJSON *g_json = cJSON_GetObjectItemCaseSensitive(segment_color_json, "g");
                cJSON *b_json = cJSON_GetObjectItemCaseSensitive(segment_color_json, "b");

                if (!cJSON_IsNumber(r_json) || !cJSON_IsNumber(g_json) || !cJSON_IsNumber(b_json) ||
                    r_json->valueint < 0 || r_json->valueint > 255 ||
                    g_json->valueint < 0 || g_json->valueint > 255 ||
                    b_json->valueint < 0 || b_json->valueint > 255) {
                    cJSON_Delete(root);
                    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid color");
                    return ESP_FAIL;
                }

                color = (rgb_t){
                    .r = (uint8_t)r_json->valueint,
                    .g = (uint8_t)g_json->valueint,
                    .b = (uint8_t)b_json->valueint,
                };
            }
            segments[segments_count].color = color;
            segments[segments_count].text = part;
            segments_count++;
        }
    }


    text_display_config_t config = {
        .speed_ms = speed_ms,
        .segment_count = segments_count,
        .segments = segments,
        .continuous = continuous
    };

    esp_err_t err = s_text_handler(&config);
    ESP_LOGD(TAG, "HTTP minimum free stack: %u bytes",
         (unsigned)uxTaskGetStackHighWaterMark(NULL));
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(
            req, HTTPD_400_BAD_REQUEST, "Invalid text configuration"
        );
    }
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to display text");
        return ESP_FAIL;
    }

    return httpd_resp_sendstr(req, "OK");
}

static esp_err_t demo_animation_handler(httpd_req_t *req) {
    set_cors_headers(req);

    esp_err_t err = s_demo_animation_handler();
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to enable demo animation");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    return ESP_OK;
}

static esp_err_t animation_handler(httpd_req_t *req) {
    set_cors_headers(req);

    if (req->content_len > UPLOADED_ANIMATION_MAX_PIXELS * 3) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Content length exceeds limits");
        return ESP_FAIL;
    }
    char query[128];

    esp_err_t err = httpd_req_get_url_query_str(req, query, sizeof(query));
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query string");
        return ESP_FAIL;
    }
    char value[16];
    if (httpd_query_key_value(query, "frames", value, sizeof(value)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing frames parameter");
        return ESP_FAIL;
    }

    char *end = NULL;
    long frames = strtol(value, &end, 10);
    if (*end != '\0' || frames <= 0 || frames > UPLOADED_ANIMATION_MAX_FRAMES) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid frames parameter");
        return ESP_FAIL;
    }

    size_t expected_len = (size_t)frames * s_width * s_height * 3;
    if (req->content_len != expected_len) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid length");
        return ESP_FAIL;
    }

    if (httpd_query_key_value(query, "loop", value, sizeof(value)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing loop parameter");
        return ESP_FAIL;
    }

    long loop = strtol(value, &end, 10);
    if (*end != '\0' || loop < 0 || loop > 1) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid loop parameter");
        return ESP_FAIL;
    }

    long speed = 0;
    if (httpd_query_key_value(query, "speedMs", value, sizeof(value)) == ESP_OK) {
        speed = strtol(value, &end, 10);
        if (*end != '\0' || speed < 0 || speed > 5000) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid speedMs parameter");
            return ESP_FAIL;
        }
    }

    size_t received_total = 0;

    while (received_total < req->content_len) {
        int received = httpd_req_recv(
            req,
            (char *)s_animation_upload_buffer + received_total,
            req->content_len - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive request body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    esp_err_t handler_err = s_animation_handler(
        s_animation_upload_buffer,
        req->content_len,
        s_width,
        s_height,
        (uint16_t)frames,
        (uint32_t)speed,
        (bool)loop
    );
    if (handler_err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to handle animation");
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "OK");
    return ESP_OK;
}

static esp_err_t wifi_post_handler(httpd_req_t *req) {
    set_cors_headers(req);

    if (req->content_len == 0 || req->content_len > 256) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON length");
        return ESP_FAIL;
    }

    char body[257] = {0};

    size_t received_total = 0;

    while (received_total < req->content_len) {
        int received = httpd_req_recv(
            req,
            body + received_total,
            req->content_len - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    // Null-terminate the string
    body[received_total] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *ssid_json = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    if (!cJSON_IsString(ssid_json) || ssid_json->valuestring == NULL) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing ssid");
        return ESP_FAIL;
    }

    const char *ssid = ssid_json->valuestring;

    const char *password = "";

    cJSON *password_json = cJSON_GetObjectItemCaseSensitive(root, "password");
    if (password_json != NULL) {
        if (!cJSON_IsString(password_json) || password_json->valuestring == NULL) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid password");
            return ESP_FAIL;
        }
        password = password_json->valuestring;
    }

    esp_err_t err = s_wifi_connect_handler(ssid, password);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid WiFi credentials");
        return ESP_FAIL;
    }
    if (err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "WiFi is not in setup mode");
    }
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to handle WiFi credentials");
        return ESP_FAIL;
    }

    httpd_resp_set_status(req, "202 Accepted");
    return httpd_resp_sendstr(req, "WiFi credentials received");
}

static esp_err_t get_wifi_status_handler(httpd_req_t *req) {
    wifi_app_status_t status = {0};
    esp_err_t err = s_wifi_get_status_handler(&status);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to handle WiFi status");
        return err;
    }
    cJSON *json = cJSON_CreateObject();
    if (json == NULL) {
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to create JSON"
        );
    }
    if (cJSON_AddStringToObject(json, "ssid", status.ssid) == NULL) {
        cJSON_Delete(json);
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to build JSON"
        );
    }
    if (status.ip_address[0] != '\0') {
        if (cJSON_AddStringToObject(json, "ip", status.ip_address) == NULL) {
            cJSON_Delete(json);
            return httpd_resp_send_err(
                req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to build JSON"
            );
        }
    } else {
        if (cJSON_AddNullToObject(json, "ip") == NULL) {
            cJSON_Delete(json);
            return httpd_resp_send_err(
                req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to build JSON"
            );
        }
    }
    if (cJSON_AddBoolToObject(json, "credentials_saved", status.credentials_saved) == NULL) {
        cJSON_Delete(json);
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to build JSON"
        );
    }
    if (cJSON_AddStringToObject(json, "state", wifi_state_to_string(status.state)) == NULL) {
        cJSON_Delete(json);
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to build JSON"
        );
    }
    char *json_str = cJSON_PrintUnformatted(json);
    if (json_str == NULL) {
        cJSON_Delete(json);
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to serialize JSON"
        );
    }
    httpd_resp_set_status(req, HTTPD_200);
    httpd_resp_set_type(req, "application/json");
    esp_err_t result = httpd_resp_sendstr(req, json_str);
    cJSON_free(json_str);
    cJSON_Delete(json);
    return result;
}

static esp_err_t wifi_clear_handler(httpd_req_t *req) {
    esp_err_t clear_err =  s_wifi_clear_handler();
    if (clear_err != ESP_OK) {
        if (clear_err == ESP_ERR_INVALID_STATE) {
            httpd_resp_set_status(req, "409 Conflict");
            return httpd_resp_sendstr(req, "WiFi is not in proper state");
        }
        return httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to clear wifi data"
        );
    }
    httpd_resp_set_status(req, "204 No Content");
    esp_err_t response_err = httpd_resp_send(req, NULL, 0);
    esp_err_t switch_err = s_wifi_switch_to_ap_handler();
    if (switch_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to switch to AP: %s",
                esp_err_to_name(switch_err));
    }

    return response_err;
}

static esp_err_t fill_color_handler(httpd_req_t *req) {
    if (req->content_len == 0 || req->content_len > COLOR_BODY_MAX_LEN) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON length");
        return ESP_FAIL;
    }

    size_t received_total = 0;

    while (received_total < req->content_len) {
        int received = httpd_req_recv(
            req,
            s_fill_color_json_buffer + received_total,
            req->content_len - received_total
        );

        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
            return ESP_FAIL;
        }

        if (received <= 0) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive body");
            return ESP_FAIL;
        }

        received_total += received;
    }

    // Null-terminate the string
    s_fill_color_json_buffer[received_total] = '\0';
    rgb_t received_color;

    cJSON *root = cJSON_Parse(s_fill_color_json_buffer);
    if (root == NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *r_json = cJSON_GetObjectItemCaseSensitive(root, "r");
    if (r_json == NULL || !cJSON_IsNumber(r_json)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing r");
        return ESP_FAIL;
    }
    if (r_json->valuedouble < 0 || r_json->valuedouble > 255) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "r has value out of 0-255 range");
        return ESP_FAIL;
    }
    received_color.r = (uint8_t)r_json->valueint;

    cJSON *g_json = cJSON_GetObjectItemCaseSensitive(root, "g");
    if (g_json == NULL || !cJSON_IsNumber(g_json)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing g");
        return ESP_FAIL;
    }
    if (g_json->valuedouble < 0 || g_json->valuedouble > 255) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "g has value out of 0-255 range");
        return ESP_FAIL;
    }
    received_color.g = (uint8_t)g_json->valueint;

    cJSON *b_json = cJSON_GetObjectItemCaseSensitive(root, "b");
    if (b_json == NULL || !cJSON_IsNumber(b_json)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing b");
        return ESP_FAIL;
    }
    if (b_json->valuedouble < 0 || b_json->valuedouble > 255) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "b has value out of 0-255 range");
        return ESP_FAIL;
    }
    received_color.b = (uint8_t)b_json->valueint;

    esp_err_t handler_err = s_fill_color_handler(received_color);
    cJSON_Delete(root);
    if (handler_err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to fill color");
        return ESP_FAIL;
    }

    return httpd_resp_sendstr(req, "OK");
}

static esp_err_t disable_display_handler(httpd_req_t *req) {
    esp_err_t err = s_display_disable_handler();
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to disable display");
        return ESP_FAIL;
    }

    return httpd_resp_sendstr(req, "OK");
}

static const httpd_uri_t index_uri = {
    .uri = "/",
    .method = HTTP_GET,
    .handler = index_handler,
    .user_ctx = NULL
};

static const httpd_uri_t style_uri = {
    .uri = "/style.css",
    .method = HTTP_GET,
    .handler = style_handler,
    .user_ctx = NULL
};

static const httpd_uri_t script_uri = {
    .uri = "/app.js",
    .method = HTTP_GET,
    .handler = script_handler,
    .user_ctx = NULL
};

static const httpd_uri_t health_check_uri = {
    .uri = "/health",
    .method = HTTP_GET,
    .handler = health_check_handler,
    .user_ctx = NULL
};

static const httpd_uri_t frame_draw_uri = {
    .uri = "/frame",
    .method = HTTP_POST,
    .handler = frame_draw_handler,
    .user_ctx = NULL
};

static const httpd_uri_t demo_enable_uri = {
    .uri = "/demo",
    .method = HTTP_POST,
    .handler = demo_enable_handler,
    .user_ctx = NULL
};

static const httpd_uri_t brightness_uri = {
    .uri = "/brightness",
    .method = HTTP_POST,
    .handler = brightness_handler,
    .user_ctx = NULL
};

static const httpd_uri_t text_uri = {
    .uri = "/text",
    .method = HTTP_POST,
    .handler = text_handler,
    .user_ctx = NULL
};

static const httpd_uri_t text_options_uri = {
    .uri = "/text",
    .method = HTTP_OPTIONS,
    .handler = options_handler,
    .user_ctx = NULL
};

static const httpd_uri_t get_display_uri = {
    .uri = "/display",
    .method = HTTP_GET,
    .handler = get_display_handler,
    .user_ctx = NULL
};

static const httpd_uri_t animation_uri = {
    .uri = "/animation",
    .method = HTTP_POST,
    .handler = animation_handler,
    .user_ctx = NULL
};

static const httpd_uri_t demo_animation_uri = {
    .uri = "/animation/demo",
    .method = HTTP_POST,
    .handler = demo_animation_handler,
    .user_ctx = NULL
};

static const httpd_uri_t animation_options_uri = {
    .uri = "/animation",
    .method = HTTP_OPTIONS,
    .handler = options_handler,
    .user_ctx = NULL
};

static const httpd_uri_t demo_animation_options_uri = {
    .uri = "/animation/demo",
    .method = HTTP_OPTIONS,
    .handler = options_handler,
    .user_ctx = NULL
};

static const httpd_uri_t post_wifi_uri = {
    .uri = "/wifi",
    .method = HTTP_POST,
    .handler = wifi_post_handler,
    .user_ctx = NULL
};

static const httpd_uri_t get_wifi_uri = {
    .uri = "/wifi",
    .method = HTTP_GET,
    .handler = get_wifi_status_handler,
    .user_ctx = NULL
};

static const httpd_uri_t clear_wifi_uri = {
    .uri = "/wifi",
    .method = HTTP_DELETE,
    .handler = wifi_clear_handler,
    .user_ctx = NULL
};
static const httpd_uri_t fill_color_uri = {
    .uri = "/fill",
    .method = HTTP_POST,
    .handler = fill_color_handler,
    .user_ctx = NULL
};

static const httpd_uri_t disable_display_uri = {
    .uri = "/sleep",
    .method = HTTP_POST,
    .handler = disable_display_handler,
    .user_ctx = NULL
};

static const httpd_uri_t *const s_routes[] = {
    &health_check_uri,
    &frame_draw_uri,
    &index_uri,
    &style_uri,
    &script_uri,
    &brightness_uri,
    &text_uri,
    &text_options_uri,
    &get_display_uri,
    &animation_uri,
    &animation_options_uri,
    &demo_animation_uri,
    &demo_animation_options_uri,
    &demo_enable_uri,
    &post_wifi_uri,
    &get_wifi_uri,
    &clear_wifi_uri,
    &fill_color_uri,
    &disable_display_uri
};

esp_err_t http_server_app_start(
    uint16_t display_width,
    uint16_t display_height,
    http_frame_handler_t frame_handler,
    http_demo_handler_t demo_handler,
    http_brightness_handler_t brightness_handler,
    http_text_handler_t text_handler,
    http_animation_handler_t animation_handler,
    http_demo_animation_handler_t demo_animation_handler,
    http_wifi_connect_handler_t wifi_connect_handler,
    http_wifi_get_status_handler_t wifi_get_status_handler,
    http_wifi_clear_handler_t wifi_clear_handler,
    http_wifi_switch_to_ap_handler_t wifi_switch_to_ap_handler,
    http_fill_color_handler_t fill_color_handler,
    http_display_disable_handler_t display_disable_handler
) {
    if (frame_handler == NULL) {
        ESP_LOGE(TAG, "Frame handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (demo_handler == NULL) {
        ESP_LOGE(TAG, "Demo handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (brightness_handler == NULL) {
        ESP_LOGE(TAG, "Brightness handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (text_handler == NULL) {
        ESP_LOGE(TAG, "Text handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (animation_handler == NULL) {
        ESP_LOGE(TAG, "Animation handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (demo_animation_handler == NULL) {
        ESP_LOGE(TAG, "Demo animation handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (wifi_connect_handler == NULL) {
        ESP_LOGE(TAG, "WiFi connect handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (wifi_get_status_handler == NULL) {
        ESP_LOGE(TAG, "WiFi get status handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (wifi_clear_handler == NULL) {
        ESP_LOGE(TAG, "WiFi clear handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (wifi_switch_to_ap_handler == NULL) {
        ESP_LOGE(TAG, "WiFi switch to ap handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (fill_color_handler == NULL) {
        ESP_LOGE(TAG, "Fill color handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    if (display_disable_handler == NULL) {
        ESP_LOGE(TAG, "Disable display handler cannot be NULL");
        return ESP_ERR_INVALID_ARG;
    }
    s_frame_size_bytes = display_height * display_width * 3;
    s_width = display_width;
    s_height = display_height;
    s_frame_handler = frame_handler;
    s_demo_handler = demo_handler;
    s_brightness_handler = brightness_handler;
    s_text_handler = text_handler;
    s_animation_handler = animation_handler;
    s_demo_animation_handler = demo_animation_handler;
    s_wifi_connect_handler = wifi_connect_handler;
    s_wifi_get_status_handler = wifi_get_status_handler;
    s_wifi_clear_handler = wifi_clear_handler;
    s_wifi_switch_to_ap_handler = wifi_switch_to_ap_handler;
    s_fill_color_handler = fill_color_handler;
    s_display_disable_handler = display_disable_handler;
    if (s_server != NULL) {
        return ESP_OK;
    }
    
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = sizeof(s_routes) / sizeof(s_routes[0]);
    config.stack_size = 8192;
    
    ESP_RETURN_ON_ERROR(httpd_start(&s_server, &config), TAG, "Failed to start HTTP server");

    for (size_t i = 0; i < sizeof(s_routes) / sizeof(s_routes[0]); i++) {
        esp_err_t err = httpd_register_uri_handler(s_server, s_routes[i]);

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to register %s: %s",
                    s_routes[i]->uri, esp_err_to_name(err));

            httpd_stop(s_server);
            s_server = NULL;
            return err;
        }
    }
    return ESP_OK;
}
