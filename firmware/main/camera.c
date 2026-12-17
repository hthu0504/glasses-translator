#include <stdbool.h>
#include "esp_camera.h"
#include "esp_log.h"

static const char *TAG = "LG_CAMERA";

esp_err_t lg_camera_test(void)
{
    camera_config_t config = {
        .pin_pwdn = -1,
        .pin_reset = -1,

        .pin_xclk = 10,
        .pin_sccb_sda = 40,
        .pin_sccb_scl = 39,

        .pin_d7 = 48,
        .pin_d6 = 11,
        .pin_d5 = 12,
        .pin_d4 = 14,
        .pin_d3 = 16,
        .pin_d2 = 18,
        .pin_d1 = 17,
        .pin_d0 = 15,

        .pin_vsync = 38,
        .pin_href = 47,
        .pin_pclk = 13,

        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,

        .pixel_format = PIXFORMAT_JPEG,
        .frame_size = FRAMESIZE_QVGA,
        .jpeg_quality = 12,
        .fb_count = 1,
        .fb_location = CAMERA_FB_IN_DRAM,
        .grab_mode = CAMERA_GRAB_WHEN_EMPTY
    };

    esp_err_t err = esp_camera_init(&config);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera initialization failed");
        return err;
    }

    ESP_LOGI(TAG, "Camera initialized");

    camera_fb_t *fb = esp_camera_fb_get();

    if (!fb) {
        ESP_LOGE(TAG, "Capture failed");
        esp_camera_deinit();
        return ESP_FAIL;
    }

    bool jpeg_ok = fb->len >= 4 &&
        fb->buf[0] == 0xFF &&
        fb->buf[1] == 0xD8 &&
        fb->buf[fb->len - 2] == 0xFF &&
        fb->buf[fb->len - 1] == 0xD9;

    ESP_LOGI(TAG, "Image: %zu bytes", fb->len);
    ESP_LOGI(TAG, "JPEG: %s", jpeg_ok ? "OK" : "INVALID");

    esp_camera_fb_return(fb);
    esp_camera_deinit();

    return jpeg_ok ? ESP_OK : ESP_FAIL;
}