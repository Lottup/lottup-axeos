#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#include "lottup_config.h"

static const char * TAG = "lottup_config";
static const char * NAMESPACE = "lottup";

static SemaphoreHandle_t lock;

void lottup_config_init(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();
}

static bool open_ns(nvs_open_mode_t mode, nvs_handle_t * h)
{
    lottup_config_init();
    esp_err_t err = nvs_open(NAMESPACE, mode, h);
    if (err != ESP_OK && !(mode == NVS_READONLY && err == ESP_ERR_NVS_NOT_FOUND)) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
    }
    return err == ESP_OK;
}

static void commit_close(nvs_handle_t h, esp_err_t err, const char * key)
{
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) ESP_LOGE(TAG, "Failed to save %s: %s", key, esp_err_to_name(err));
    nvs_close(h);
}

bool lottup_config_get_bool(const char * key, bool fallback)
{
    return lottup_config_get_u16(key, fallback ? 1 : 0) != 0;
}

void lottup_config_set_bool(const char * key, bool value)
{
    lottup_config_set_u16(key, value ? 1 : 0);
}

uint16_t lottup_config_get_u16(const char * key, uint16_t fallback)
{
    nvs_handle_t h;
    uint16_t value = fallback;
    lottup_config_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    if (open_ns(NVS_READONLY, &h)) {
        if (nvs_get_u16(h, key, &value) != ESP_OK) value = fallback;
        nvs_close(h);
    }
    xSemaphoreGive(lock);
    return value;
}

void lottup_config_set_u16(const char * key, uint16_t value)
{
    nvs_handle_t h;
    lottup_config_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    if (open_ns(NVS_READWRITE, &h)) {
        commit_close(h, nvs_set_u16(h, key, value), key);
    }
    xSemaphoreGive(lock);
}

float lottup_config_get_float(const char * key, float fallback)
{
    char buf[24];
    if (!lottup_config_get_str(key, buf, sizeof(buf), NULL) || !buf[0]) return fallback;
    float value;
    return sscanf(buf, "%f", &value) == 1 ? value : fallback;
}

void lottup_config_set_float(const char * key, float value)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%.3f", value);
    lottup_config_set_str(key, buf);
}

bool lottup_config_get_str(const char * key, char * buf, size_t len, const char * fallback)
{
    nvs_handle_t h;
    bool found = false;
    buf[0] = '\0';
    lottup_config_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    if (open_ns(NVS_READONLY, &h)) {
        size_t size = len;
        found = nvs_get_str(h, key, buf, &size) == ESP_OK;
        nvs_close(h);
    }
    xSemaphoreGive(lock);
    if (!found) {
        if (fallback) strlcpy(buf, fallback, len);
        else buf[0] = '\0';
    }
    return found;
}

void lottup_config_set_str(const char * key, const char * value)
{
    nvs_handle_t h;
    lottup_config_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    if (open_ns(NVS_READWRITE, &h)) {
        commit_close(h, nvs_set_str(h, key, value ? value : ""), key);
    }
    xSemaphoreGive(lock);
}
